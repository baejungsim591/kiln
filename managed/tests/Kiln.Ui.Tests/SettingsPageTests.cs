// SPDX-License-Identifier: MIT
// The Kiln shell's Settings section without drawing (SettingsForm.cs, KilnSettingsPage.cs, SettingsInspector.cs' facts,
// UiSettingsActions.cs; lane C3 of the in-game UI redesign, plates 02, 16, 17): a key's words, numbers and ranges, line
// wrapping; the Modified / Needs restart markers; the directory's search and order; live apply with one Undo step per gesture,
// Undo, Reset to defaults keeping locked values; a mod's configs as fields and a change saved through ConfigScreens' tick;
// Settings > Kiln (kiln.json's new game-look keys); mods' action rows; the page's routes. No game.
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033 // the redesign's experimental surface

namespace Kiln.SettingsPageTests;

public enum PinPriority
{
    NearestAltar = 0,
    HighestLevel = 1,
    PinnedAltar = 2,
}

public sealed class MapSection
{
    [Comment("Mark your pinned Flame Altar on the compass.")]
    public bool ShowAltarPins { get; set; } = true;

    [Comment("Choose how far from a Flame Altar its compass pin remains visible.")]
    [Range(40, 240, 10), RequiresRestart]
    public int TrackingRadius { get; set; } = 160;

    public PinPriority PinPriority { get; set; } = PinPriority.NearestAltar;
}

public sealed class AltarConfig
{
    public MapSection MapAndCompass { get; set; } = new();

    [Range(0, 1, 0.05)]
    public double GlowStrength { get; set; } = 0.5;

    [Range(1, 10, SoftMax = true)]
    public int LedgerPages { get; set; } = 3;

    public TimeSpan Refresh { get; set; } = TimeSpan.FromSeconds(30);

    public string Greeting { get; set; } = "Well met";
}

public sealed class KilnOwnConfig
{
    public bool MainMenuFooter { get; set; } = true;
}

// The test assembly's namespace Kiln.Ui (GameTextStyleTests) hides the class Kiln.Ui here: its public method through reflection.
internal static class UiApi
{
    private static readonly System.Reflection.MethodInfo Add =
        typeof(UiSettingsActions).Assembly.GetType("Kiln.Ui")!.GetMethod("AddSettingsActions")!;

    public static IDisposable AddSettingsActions(string modId, UiSettingsActions actions)
    {
        try { return (IDisposable)Add.Invoke(null, [modId, actions])!; }
        catch (System.Reflection.TargetInvocationException e) when (e.InnerException is { } inner)
        {
            System.Runtime.ExceptionServices.ExceptionDispatchInfo.Throw(inner);
            throw;
        }
    }
}

public sealed class TextTests
{
    [Theory]
    [InlineData("trackingRadius", "Tracking radius")]
    [InlineData("mapAndCompass.trackingRadius", "Tracking radius")]
    [InlineData("max_FPS", "Max FPS")]
    [InlineData("DimOnly", "Dim only")]
    [InlineData("HTTPServer", "HTTP server")]
    [InlineData("useDLSS", "Use DLSS")]
    [InlineData("fsr3Mode", "Fsr3 mode")]
    [InlineData("menus", "Menus")]
    [InlineData("pin-priority", "Pin priority")]
    [InlineData("", "")]
    [InlineData("slot2Count", "Slot2 count")]
    [InlineData("maxHP", "Max HP")]
    [InlineData("größeDerKarte", "Größe der karte")]
    [InlineData("rules.pvp.friendlyFire", "Friendly fire")]
    [InlineData("frost-edge", "Frost edge")]
    public void A_key_reads_as_words(string key, string words) => Assert.Equal(words, SettingsText.Humanize(key));

    [Theory]
    [InlineData("\"mapAndCompass.trackingRadius\" must be in [40, 240] (got 300)", "Tracking radius must be in [40, 240] (got 300)")]
    [InlineData("flame-altars-client: 'mapAndCompass.trackingRadius' is the server's value while you are connected (synced); it can be changed after leaving",
        "Tracking radius is the server's value while you are connected (synced); it can be changed after leaving")]
    [InlineData("flame-altars-client: 'MapAndCompass.TrackingRadius' was not changed: cannot write C:/k/config/f.json: denied",
        "Tracking radius was not changed: cannot write C:/k/config/f.json: denied")]
    [InlineData("invalid value", "Invalid value")]
    public void A_refusal_reads_in_words_without_the_raw_ids(string error, string words) =>
        Assert.Equal(words, SettingsText.Reason(error, "flame-altars-client", "mapAndCompass.trackingRadius", "Tracking radius"));

    [Fact]
    public void A_value_typed_past_a_soft_end_is_kept_and_a_slider_value_snaps_to_the_step()
    {
        // [Range(0, 1, 0.05, SoftMax = true)] on a double: the inspector's exact value may pass the soft end
        var haze = new ConfigEntry("haze", "float", null, 0.5, 0.5, 0.5, 0, 1, [], false, false) { Step = 0.05, SoftMax = true };
        Assert.Equal(1.5, ConfigFields.FromSetting(haze, 1.5));
        Assert.Equal(0.35, ConfigFields.FromSetting(haze, 0.33));
        var pages = new ConfigEntry("pages", "int", null, 3, 3, 3, 1, 10, [], false, false) { SoftMax = true };
        Assert.Equal(25, ConfigFields.FromSetting(pages, 25.0));
    }

    [Fact]
    public void Numbers_ranges_and_the_slider_format_carry_the_unit()
    {
        var f = new SettingField { Key = "r", Label = "Radius", Kind = SettingControl.Slider, Min = 40, Max = 240, Step = 10, Unit = " m" };
        Assert.Equal("180 m", SettingsText.Number(f, 180));
        Assert.Equal("40–240 m", SettingsText.Range(f));
        Assert.Equal("%.0f m", SettingsText.SliderFormat(f));
        var pct = f with { Unit = "%", Digits = 1, SoftMax = true };
        Assert.Equal("%.1f%%", SettingsText.SliderFormat(pct));
        Assert.Equal("40.0–240.0% (higher values can be typed)", SettingsText.Range(pct));
        Assert.Equal(2, SettingsText.DigitsOf(0.05));
        Assert.Equal(0, SettingsText.DigitsOf(10));
        Assert.Equal(1, SettingsText.DigitsOf(0.5));
    }

    [Fact]
    public void A_value_in_words()
    {
        var toggle = new SettingField { Key = "t", Label = "T", Kind = SettingControl.Toggle };
        Assert.Equal("On", SettingsText.Value(toggle, true));
        Assert.Equal("Off", SettingsText.Value(toggle, false));
        Assert.Equal("Off · On", SettingsText.ChoiceList(toggle));
        var choice = new SettingField
        {
            Key = "c", Label = "C", Kind = SettingControl.Choice,
            Choices = [new("NearestAltar", "Nearest altar"), new("PinnedAltar", "Pinned altar")],
        };
        Assert.Equal("Pinned altar", SettingsText.Value(choice, "pinnedaltar"));
        Assert.Equal("Highest level", SettingsText.Value(choice, "HighestLevel"));  // not offered (any more): its words
        Assert.Equal("Nearest altar · Pinned altar", SettingsText.ChoiceList(choice));
    }

    [Fact]
    public void Lines_wrap_at_spaces_and_keep_breaks()
    {
        static float Width(string s) => s.Length;
        Assert.Equal(["Choose how far", "from a Flame", "Altar its pin"], SettingsText.Wrap("Choose how far from a Flame Altar its pin", 14, Width));
        Assert.Equal(["Supercalifragilistic", "is long"], SettingsText.Wrap("Supercalifragilistic is long", 10, Width));
        Assert.Equal(["One", "Two"], SettingsText.Wrap("One\nTwo", 40, Width));
        Assert.Empty(SettingsText.Wrap("", 40, Width));
    }
}

public sealed class ModelTests
{
    private static SettingField F(string key, object? value, object? def, string? locked = null, bool restart = false, object? active = null) => new()
    {
        Key = key, Label = key, Kind = value is bool ? SettingControl.Toggle : value is double ? SettingControl.Slider : SettingControl.Text,
        Value = value, Default = def, Locked = locked, RequiresRestart = restart, Active = active,
    };

    [Fact]
    public void Needs_restart_comes_before_modified_and_a_locked_value_never_counts()
    {
        Assert.Equal(SettingsMarker.None, SettingsMarkers.Of([F("a", true, true), F("b", 2.0, 2.0)]));
        Assert.Equal(SettingsMarker.None, SettingsMarkers.Of([F("a", true, false, locked: "Server-locked")]));
        Assert.Equal(SettingsMarker.None, SettingsMarkers.Of([F("a", "x", null)]));  // no default: nothing to differ from
        Assert.Equal(SettingsMarker.Modified, SettingsMarkers.Of([F("a", true, false)]));
        Assert.Equal(SettingsMarker.NeedsRestart,
            SettingsMarkers.Of([F("a", true, false), F("r", 180.0, 160.0, restart: true, active: 160.0)]));
        // saved for the next launch, and the next launch came: running what was saved
        Assert.Equal(SettingsMarker.Modified, SettingsMarkers.Of([F("r", 180.0, 160.0, restart: true, active: 180.0)]));
    }

    private static SettingsOwner O(string id, string name, SettingsOwnerKind kind, string? mod = null, int order = int.MaxValue) =>
        new(id, name, kind, [], mod, Order: order);

    [Fact]
    public void The_directory_lists_Kiln_then_Graphics_then_the_mods_in_load_order_and_searches_names_and_ids()
    {
        SettingsOwner[] owners =
        [
            O("lantern-keeper", "Lantern Keeper", SettingsOwnerKind.Mod, "lantern-keeper"),
            O("graphics", "Graphics", SettingsOwnerKind.Graphics),
            O("journal", "Cartographer’s Journal", SettingsOwnerKind.Mod, "journal", 3),
            O("flame-altars", "Flame Altars", SettingsOwnerKind.Mod, "flame-altars", 0),
            O("kiln", "Kiln", SettingsOwnerKind.Kiln, "kiln"),
            O("hearth", "Hearth & Home", SettingsOwnerKind.Mod, "hearth", 2),
            O("ashen", "Ashen Routes", SettingsOwnerKind.Mod, "ashen"),
        ];
        var (kiln, mods) = SettingsDirectory.Filter(owners, "");
        Assert.Equal(["kiln", "graphics"], kiln.Select(o => o.Id));
        // load order (plate 02), then the ones no load order knows by name
        Assert.Equal(["flame-altars", "hearth", "journal", "ashen", "lantern-keeper"], mods.Select(o => o.Id));
        (kiln, mods) = SettingsDirectory.Filter(owners, "  LANTERN ");
        Assert.Empty(kiln);
        Assert.Equal(["lantern-keeper"], mods.Select(o => o.Id));
        (_, mods) = SettingsDirectory.Filter(owners, "flame-al");  // the id too
        Assert.Equal(["flame-altars"], mods.Select(o => o.Id));
        (kiln, mods) = SettingsDirectory.Filter(owners, "zzz");
        Assert.Empty(kiln);
        Assert.Empty(mods);
    }

    [Fact]
    public void A_mod_named_like_one_of_Kilns_own_owners_keeps_its_own_id()
    {
        Assert.Equal("flame-altars", SettingsOwners.IdOf("flame-altars"));
        Assert.Equal("mod:graphics", SettingsOwners.IdOf("graphics"));
        Assert.Equal("mod:kiln", SettingsOwners.IdOf("kiln"));
    }

    private sealed class Store : ISettingsTarget
    {
        public readonly Dictionary<string, object> Values = [];
        public readonly List<(string Key, object Value)> Sets = [];

        public void Set(string owner, string key, object value)
        {
            Values[owner + "/" + key] = value;
            Sets.Add((key, value));
        }
    }

    private static readonly SettingField Radius = new()
    {
        Key = "radius", Label = "Tracking radius", Kind = SettingControl.Slider, Value = 160.0, Default = 160.0, Min = 40, Max = 240, Step = 10,
    };

    [Fact]
    public void A_change_applies_at_once_and_Undo_takes_it_back()
    {
        var e = new SettingsEditor();
        var s = new Store();
        var pins = new SettingField { Key = "pins", Label = "Show altar pins", Kind = SettingControl.Toggle, Value = true, Default = true };
        Assert.False(e.History.CanUndo("altars"));
        e.Change(s, "altars", pins, false, false, 0);
        Assert.Equal(false, s.Values["altars/pins"]);
        Assert.True(e.History.CanUndo("altars"));
        Assert.False(e.History.CanUndo("hearth"));  // per owner
        Assert.True(e.Undo(s, "altars", 10));
        Assert.Equal(true, s.Values["altars/pins"]);
        Assert.False(e.Undo(s, "altars", 20));
    }

    [Fact]
    public void A_slider_drag_is_held_and_applied_once_as_one_undo_step()
    {
        var e = new SettingsEditor();
        var s = new Store();
        e.Change(s, "altars", Radius, 170.0, true, 0);
        e.Change(s, "altars", Radius, 190.0, true, 16);
        Assert.Empty(s.Sets);                                      // a drag shows, it does not apply yet
        Assert.Equal(190.0, e.Shown("altars", Radius));
        Assert.True(e.Holding("altars", "radius"));
        e.End(s, "altars", "radius", 32);
        Assert.Equal([("radius", (object)190.0)], s.Sets);
        Assert.Equal(160.0, e.Shown("altars", Radius));             // the field's own value now (the source has 190)
        Assert.Equal(1, e.History.Count("altars"));
        e.Undo(s, "altars", 5000);
        Assert.Equal(160.0, s.Values["altars/radius"]);
    }

    [Fact]
    public void A_live_drag_applies_as_it_moves_and_Esc_puts_it_back()
    {
        var e = new SettingsEditor();
        var s = new Store();
        var opacity = Radius with { Key = "opacity", LiveDrag = true, Value = 100.0, Default = 100.0 };
        e.Change(s, "kiln", opacity, 90.0, true, 0);
        e.Change(s, "kiln", opacity, 80.0, true, 16);
        Assert.Equal(80.0, s.Values["kiln/opacity"]);
        Assert.Equal(0, e.History.Count("kiln"));
        e.Cancel(s, "kiln", "opacity");
        Assert.Equal(100.0, s.Values["kiln/opacity"]);
        Assert.False(e.HoldingAny);
        Assert.Equal(0, e.History.Count("kiln"));
    }

    [Fact]
    public void Wheel_notches_close_together_are_one_step_and_a_pause_starts_another()
    {
        var e = new SettingsEditor();
        var s = new Store();
        e.Change(s, "altars", Radius, 170.0, false, 0);
        e.Change(s, "altars", Radius with { Value = 170.0 }, 180.0, false, 300);
        e.Change(s, "altars", Radius with { Value = 180.0 }, 190.0, false, 600);
        Assert.Equal(1, e.History.Count("altars"));
        e.Change(s, "altars", Radius with { Value = 190.0 }, 200.0, false, 600 + SettingsHistory.MergeMs + 1);
        Assert.Equal(2, e.History.Count("altars"));
        e.Undo(s, "altars", 5000);
        Assert.Equal(190.0, s.Values["altars/radius"]);
        e.Undo(s, "altars", 5000);
        Assert.Equal(160.0, s.Values["altars/radius"]);            // the first value of the merged step
    }

    [Fact]
    public void Another_field_changing_applies_a_held_gesture_first()
    {
        var e = new SettingsEditor();
        var s = new Store();
        e.Change(s, "altars", Radius, 200.0, true, 0);
        var pins = new SettingField { Key = "pins", Label = "Pins", Kind = SettingControl.Toggle, Value = true, Default = true };
        e.Change(s, "altars", pins, false, false, 10);
        Assert.Equal([("radius", (object)200.0), ("pins", false)], s.Sets);
        Assert.Equal(2, e.History.Count("altars"));
    }

    [Fact]
    public void A_locked_field_takes_no_change_and_the_same_value_records_nothing()
    {
        var e = new SettingsEditor();
        var s = new Store();
        e.Change(s, "altars", Radius with { Locked = "Server-locked" }, 200.0, false, 0);
        e.Change(s, "altars", Radius, 160.0, false, 0);
        Assert.Empty(s.Sets);
        Assert.False(e.History.CanUndo("altars"));
    }

    [Fact]
    public void Reset_to_defaults_keeps_locked_values_and_is_one_undo_step()
    {
        var e = new SettingsEditor();
        var s = new Store();
        SettingField[] fields =
        [
            Radius with { Value = 180.0 },
            new() { Key = "pins", Label = "Pins", Kind = SettingControl.Toggle, Value = false, Default = true },
            new() { Key = "limit", Label = "World altar limit", Kind = SettingControl.Slider, Value = 6.0, Default = 4.0, Locked = "Server-locked" },
            new() { Key = "note", Label = "Note", Kind = SettingControl.Text, Value = "hi", Default = null },
            new() { Key = "mode", Label = "Mode", Kind = SettingControl.Choice, Value = "a", Default = "a" },
        ];
        Assert.Equal(["radius", "pins"], SettingsEditor.ResetPlan(fields).Select(f => f.Key));
        Assert.Equal(2, e.Reset(s, "altars", fields, 0));
        Assert.Equal(160.0, s.Values["altars/radius"]);
        Assert.Equal(true, s.Values["altars/pins"]);
        Assert.False(s.Values.ContainsKey("altars/limit"));
        Assert.Equal(1, e.History.Count("altars"));
        Assert.True(e.Undo(s, "altars", 10));
        Assert.Equal(180.0, s.Values["altars/radius"]);
        Assert.Equal(false, s.Values["altars/pins"]);
    }

    [Fact]
    public void The_history_keeps_its_last_steps()
    {
        var h = new SettingsHistory();
        for (var i = 0; i < SettingsHistory.Depth + 5; i++) h.Record("o", "k" + i, i, i * 10_000);
        Assert.Equal(SettingsHistory.Depth, h.Count("o"));
        Assert.Equal("k" + (SettingsHistory.Depth + 4), h.Pop("o")![0].Key);
    }

    [Fact]
    public void The_inspector_explains_a_slider_a_choice_and_a_pending_restart()
    {
        var radius = Radius with { Unit = " m", Value = 180.0, RequiresRestart = true, Active = 160.0, Who = SettingWho.Player };
        Assert.Equal([("Current", "180 m"), ("Default", "160 m"), ("Range", "40–240 m"), ("Increment", "10 m")], SettingsFacts.Value(radius, 180.0));
        Assert.Equal([("Changed by", "Player"), ("Takes effect", "Next launch")], SettingsFacts.Scope(radius));
        Assert.Equal("Active this session · 160 m", SettingsFacts.Pending(radius));
        Assert.Null(SettingsFacts.Pending(radius with { Value = 160.0 }));
        var light = new SettingField
        {
            Key = "light", Label = "Lantern light", Kind = SettingControl.Choice, Value = "MoonWhite", Default = "WarmAmber", Who = SettingWho.Server,
            Choices = [new("WarmAmber", "Warm amber"), new("MoonWhite", "Moon white"), new("ShroudBlue", "Shroud blue")],
        };
        Assert.Equal([("Current", "Moon white"), ("Default", "Warm amber"), ("Choices", "Warm amber · Moon white · Shroud blue")],
            SettingsFacts.Value(light, light.Value));
        Assert.Equal([("Changed by", "Server host"), ("Takes effect", "Immediately")], SettingsFacts.Scope(light));
    }
}

[Collection(UiSerial.Name)]
public sealed class SourceTests : IDisposable
{
    private const string Mod = "flame-altars";
    private readonly IKilnBackend _previous = Backend.Current;
    private readonly string _previousRoot = KilnPaths.Root;
    private readonly string _root = Path.Combine(Path.GetTempPath(), "kiln-settingspage-" + Guid.NewGuid().ToString("N"));
    private readonly ModContext _mod;
    private readonly ConfigFile _file;

    public SourceTests()
    {
        FakeUiTable.Install();
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        Directory.CreateDirectory(Path.Combine(_root, "config"));
        KilnPaths.Root = _root;
        KilnPaths.Config = null!;
        Config.Reset();
        ConfigScreens.ResetForTests();
        SettingsOwners.ResetForTests();
        SettingsActions.ResetForTests();
        PlayerLook.ResetForTests();
        PlayerLook.PathOverride = Path.Combine(_root, "kiln.json");
        _mod = HostAccess.CreateContext(new ModInfo(Mod, "Flame Altars", "1.0.0", _root), 0, _root);
        var previous = HostAccess.Current;
        HostAccess.Current = _mod;
        try { Config.Register<AltarConfig>(); }
        finally { HostAccess.Current = previous; }
        _file = Config.All.Single(f => f.ModId == Mod);
    }

    public void Dispose()
    {
        ConfigScreens.ResetForTests();
        SettingsOwners.ResetForTests();
        SettingsActions.ResetForTests();
        PlayerLook.ResetForTests();
        _mod.Retire();
        Config.Reset();
        KilnPaths.Root = _previousRoot;
        KilnPaths.Config = null!;
        Backend.Current = _previous;
        UiNative.ResetForTests();
        FakeUiTable.Free();
        try { Directory.Delete(_root, true); }
        catch (IOException) { }
    }

    private SettingsOwner Altars() => SettingsOwners.Source(Mod)!.Owner();

    private SettingField Field(string path) => Altars().Fields.Single(f => f.Key == _file.Id + "/" + path);

    [Fact]
    public void A_mods_config_becomes_visual_pickers_with_words_sections_and_defaults()
    {
        var o = Altars();
        Assert.Equal("Flame Altars", o.Name);
        Assert.Equal(SettingsOwnerKind.Mod, o.Kind);
        Assert.Equal(7, o.Fields.Count);
        var pins = Field("mapAndCompass.showAltarPins");
        Assert.Equal(("Show altar pins", "Map and compass", SettingControl.Toggle, (object?)true, (object?)true),
            (pins.Label, pins.Section, pins.Kind, pins.Value, pins.Default));
        Assert.Equal("Mark your pinned Flame Altar on the compass.", pins.Description);
        var radius = Field("mapAndCompass.trackingRadius");
        Assert.Equal((SettingControl.Slider, 40.0, 240.0, 10.0, 0, true), (radius.Kind, radius.Min, radius.Max, radius.Step, radius.Digits, radius.RequiresRestart));
        Assert.Equal(160.0, radius.Value);
        Assert.False(radius.RestartPending);
        var priority = Field("mapAndCompass.pinPriority");
        Assert.Equal(SettingControl.Choice, priority.Kind);
        Assert.Equal(["Nearest altar", "Highest level", "Pinned altar"], priority.Choices.Select(c => c.Label));
        Assert.Equal("NearestAltar", priority.Value);
        var glow = Field("glowStrength");
        Assert.Equal((SettingControl.Slider, 0.05, 2, "General"), (glow.Kind, glow.Step, glow.Digits, glow.Section));  // not under "Map and compass"
        Assert.True(Field("ledgerPages").SoftMax);
        var refresh = Field("refresh");
        Assert.Equal((SettingControl.Text, "30s"), (refresh.Kind, refresh.Value));
        Assert.Contains("duration", refresh.Hint);
        Assert.Equal("Well met", Field("greeting").Value);
        Assert.Equal(_file.Id + " · mapAndCompass.trackingRadius", radius.RawId);  // the raw id, for "# Show raw ID" only
        Assert.Equal(SettingsMarker.None, o.Marker);
    }

    [Fact]
    public void A_value_being_typed_applies_when_the_page_is_left()
    {
        long now = 1000;
        ConfigScreens.Clock = () => now;
        var page = new PageSettings();
        page.Editor.Change(page.Target, Mod, Field("greeting"), "Hail", inGesture: true, 0);  // typed, no Enter yet
        Assert.Equal("Well met", _file.Get("greeting"));
        page.Hidden();  // the section changed or the menu closed
        Assert.False(page.Editor.HoldingAny);
        ConfigScreens.RunCommits(all: false);  // the next tick: the burst wait is over
        Assert.Equal("Hail", _file.Get("greeting"));
        Assert.Equal("Hail", Field("greeting").Value);  // and the next visit shows it
    }

    [Fact]
    public void A_change_shows_at_once_and_the_tick_saves_it()
    {
        var src = SettingsOwners.Source(Mod)!;
        Assert.True(src.Set(_file.Id + "/mapAndCompass.showAltarPins", false));
        Assert.Equal(false, Field("mapAndCompass.showAltarPins").Value);   // shown before the tick ran
        Assert.Equal(true, _file.Get("mapAndCompass.showAltarPins"));
        Assert.True(ConfigScreens.Waiting);
        ConfigScreens.RunCommits();                                        // the tick
        Assert.Equal(false, _file.Get("mapAndCompass.showAltarPins"));
        Assert.Equal(SettingsMarker.Modified, Altars().Marker);
        Assert.True(src.Set(_file.Id + "/mapAndCompass.pinPriority", "PinnedAltar"));
        Assert.True(src.Set(_file.Id + "/glowStrength", 0.30000001192092896));  // a float slider's value: snapped to the step
        Assert.True(src.Set(_file.Id + "/greeting", "Hail"));
        ConfigScreens.RunCommits();
        Assert.Equal(PinPriority.PinnedAltar, _file.Get("mapAndCompass.pinPriority"));
        Assert.Equal(0.3, _file.Get("glowStrength"));
        Assert.Equal("Hail", _file.Get("greeting"));
        Assert.False(src.Set("nope/x", true));
        Assert.False(src.Set(_file.Id + "/nothing", true));
    }

    [Fact]
    public void Steps_close_together_are_saved_once_with_the_last_value()
    {
        // wheel notches, a held arrow key, a held pad direction: each step shows at once, the file is written (and the mod told)
        // at most once per LiveDelayMs with the last value, not once per step
        var saves = 0;
        _file.Changed += _ => saves++;
        var now = 10_000L;
        ConfigScreens.Clock = () => now;
        try
        {
            var src = SettingsOwners.Source(Mod)!;
            var key = _file.Id + "/glowStrength";
            src.Set(key, 0.55);
            now += 50;
            src.Set(key, 0.6);
            now += 50;
            src.Set(key, 0.65);
            Assert.Equal(0.65, Field("glowStrength").Value);           // shown at once
            ConfigScreens.RunCommits(all: false);                      // the tick, 100 ms after the first step
            Assert.Equal((0, 0.5), (saves, (double)_file.Get("glowStrength")!));
            now += ConfigScreens.LiveDelayMs;
            ConfigScreens.RunCommits(all: false);
            Assert.Equal((1, 0.65), (saves, (double)_file.Get("glowStrength")!));
            Assert.Equal(0.65, Field("glowStrength").Value);
            src.Set(key, 0.7);                                         // a later step: saved on its own
            ConfigScreens.RunCommits();                                // everything now (the tests' tick)
            Assert.Equal((2, 0.7), (saves, (double)_file.Get("glowStrength")!));
        }
        finally
        {
            ConfigScreens.Clock = null;
        }
    }

    [Fact]
    public void A_config_entry_takes_effect_when_a_world_runs_while_no_tick_does()
    {
        // no world (the main menu, these tests): the tick that applies and saves config edits does not run
        Assert.False(ConfigScreens.Ticking);
        Assert.Equal(("Takes effect", "When a world runs"), SettingsFacts.Scope(Field("glowStrength"))[1]);
        Assert.Equal(("Takes effect", "Next launch"), SettingsFacts.Scope(Field("mapAndCompass.trackingRadius"))[1]);
        var kiln = SettingsOwners.Source("kiln")!.Owner();
        Assert.Equal(("Takes effect", "Immediately"), SettingsFacts.Scope(kiln.Fields.Single(f => f.Key == "look.sounds"))[1]);  // kiln.json
    }

    [Fact]
    public void A_launch_time_value_is_saved_and_waits_for_the_next_launch()
    {
        var src = SettingsOwners.Source(Mod)!;
        src.Set(_file.Id + "/mapAndCompass.trackingRadius", 180.0);
        ConfigScreens.RunCommits();
        var radius = Field("mapAndCompass.trackingRadius");
        Assert.Equal(180.0, radius.Value);         // what is saved: what the next launch runs
        Assert.Equal(160.0, radius.Active);        // what runs this session
        Assert.True(radius.RestartPending);
        Assert.Equal(SettingsMarker.NeedsRestart, Altars().Marker);
        Assert.Equal("Active this session · 160", SettingsFacts.Pending(radius));
    }

    [Fact]
    public void A_refused_value_shows_its_reason_and_the_entry_keeps_its_value()
    {
        var src = SettingsOwners.Source(Mod)!;
        src.Set(_file.Id + "/refresh", "not a duration");
        ConfigScreens.RunCommits();
        var refresh = Field("refresh");
        Assert.Equal("30s", refresh.Value);
        Assert.NotNull(refresh.Error);
        Assert.DoesNotContain(_file.Id, refresh.Error);           // in words: no config id, no quoted key path
        Assert.DoesNotContain("\"refresh\"", refresh.Error);
        Assert.DoesNotContain("'refresh'", refresh.Error);
        src.Set(_file.Id + "/refresh", "5m");   // changed again: the reason goes
        Assert.Null(Field("refresh").Error);
        ConfigScreens.RunCommits();
        Assert.Equal(TimeSpan.FromMinutes(5), _file.Get("refresh"));
    }

    [Fact]
    public void A_value_past_a_soft_end_is_typed_in_the_inspector()
    {
        var src = SettingsOwners.Source(Mod)!;
        Assert.Equal(25.0, src.Typed(_file.Id + "/ledgerPages", "25"));
        Assert.Null(src.Typed(_file.Id + "/ledgerPages", "0"));   // under the hard low end
        Assert.Null(src.Typed(_file.Id + "/ledgerPages", "lots"));
    }

    [Fact]
    public void Undo_and_reset_go_through_the_source()
    {
        var e = new SettingsEditor();
        var target = new SettingsOwners.Target();
        var pins = Field("mapAndCompass.showAltarPins");
        e.Change(target, Mod, pins, false, false, 0);
        ConfigScreens.RunCommits();
        Assert.Equal(false, _file.Get("mapAndCompass.showAltarPins"));
        Assert.Equal(1, e.Reset(target, Mod, Altars().Fields, 10));
        ConfigScreens.RunCommits();
        Assert.Equal(true, _file.Get("mapAndCompass.showAltarPins"));
        e.Undo(target, Mod, 20);
        ConfigScreens.RunCommits();
        Assert.Equal(false, _file.Get("mapAndCompass.showAltarPins"));
    }

    [Fact]
    public void The_directory_lists_Kiln_and_every_mod_with_settings_or_actions()
    {
        using var row = UiApi.AddSettingsActions("lantern-keeper", new UiSettingsActions { Buttons = [new("Apply to lanterns", () => { })] });
        var all = SettingsOwners.All();
        Assert.Equal("kiln", all[0].Id);
        Assert.DoesNotContain(all, o => o.Id == "graphics");   // no graphics tools in this kiln.ui
        Assert.Contains(all, o => o.Id == Mod && o.Fields.Count == 7);
        var lanterns = all.Single(o => o.Id == "lantern-keeper");
        Assert.Equal((0, true, false), (lanterns.Fields.Count, lanterns.HasActions, lanterns.HasPage));
        Assert.Null(SettingsOwners.Source("no-such-mod"));
        SettingsOwners.GraphicsListed = true;
        Assert.Contains(SettingsOwners.All(), o => o.Id == "graphics" && o.Fields.Count > 0);
    }

    [Fact]
    public void Settings_Kiln_has_the_look_the_game_look_and_Kilns_own_configs()
    {
        var previous = HostAccess.Current;
        HostAccess.Current = null;
        try { Config.Register<KilnOwnConfig>(ConfigKind.Client, "menus"); }
        finally { HostAccess.Current = previous; }
        var kiln = SettingsOwners.Source("kiln")!.Owner();
        var keys = kiln.Fields.Select(f => f.Key).ToArray();
        Assert.Equal(["look.look", "look.opacity", "look.size", "look.text_scale", "look.sounds", "look.reduced_motion", "look.glyphs", "look.language",
            "overlay.memory_check", "menus-client/mainMenuFooter"], keys);
        var footer = kiln.Fields[^1];
        Assert.Equal(("Main menu footer", "Menus"), (footer.Label, footer.Section));
        var text = kiln.Fields.Single(f => f.Key == "look.text_scale");
        Assert.Equal((80.0, 140.0, 20.0, 100.0, "%"), (text.Min, text.Max, text.Step, text.Value, text.Unit));
        var glyphs = kiln.Fields.Single(f => f.Key == "look.glyphs");
        Assert.Equal(["Automatic (Xbox style for now)", "Xbox", "PlayStation", "Nintendo Switch"], glyphs.Choices.Select(c => c.Label));
        Assert.Equal(SettingsMarker.None, kiln.Marker);

        var src = SettingsOwners.Source("kiln")!;
        Assert.True(src.Set("look.sounds", false));
        Assert.True(src.Set("look.text_scale", 120.0));
        Assert.True(src.Set("look.glyphs", "playstation"));
        Assert.True(src.Set("look.size", 125.0));
        var cur = PlayerLook.Current;
        Assert.Equal((false, 1.2f, "playstation", 1.25f), (cur.Sounds, cur.TextScale, cur.Glyphs, cur.Scale));
        Assert.Equal(UiGlyphFamily.PlayStation, cur.GlyphFamily);
        Assert.Equal(SettingsMarker.Modified, src.Owner().Marker);
        Assert.False(src.Set("look.nothing", true));
    }

    [Fact]
    public void The_backdrops_blur_setting_shows_with_the_look()
    {
        var previous = HostAccess.Current;
        HostAccess.Current = null;
        try { Config.Register<BackdropFixture>(ConfigKind.Client, "backdrop"); }
        finally { HostAccess.Current = previous; }
        var kiln = SettingsOwners.Source("kiln")!.Owner();
        var blur = kiln.Fields.Single(f => f.Key == "backdrop-client/blurBehindMenus");
        Assert.Equal(("Blur behind menus", "Appearance", SettingControl.Choice), (blur.Label, blur.Section, blur.Kind));
        Assert.Equal(["On", "Dim only", "Off"], blur.Choices.Select(c => c.Label));
        Assert.Single(kiln.Fields, f => f.Key == "backdrop-client/blurBehindMenus");  // not again under "Backdrop"
        Assert.True(kiln.Fields.ToList().FindIndex(f => f.Key == "backdrop-client/blurBehindMenus") <
                    kiln.Fields.ToList().FindIndex(f => f.Key == "look.sounds"));
    }

    public enum BlurFixture
    {
        On = 0,
        DimOnly = 1,
        Off = 2,
    }

    public sealed class BackdropFixture
    {
        public BlurFixture BlurBehindMenus { get; set; } = BlurFixture.On;
    }

    [Fact]
    public void Action_rows_belong_to_their_mod_and_go_with_it()
    {
        var ran = 0;
        var light = "Warm amber";
        var actions = new UiSettingsActions
        {
            Description = "Relight the nearby lanterns.",
            Buttons =
            [
                new("Apply to lanterns", () => ran++) { Kind = UiButtonKind.Primary },
                new("Restore lanterns", () => throw new InvalidOperationException("no")) { Enabled = () => throw new InvalidOperationException("boom") },
            ],
            Status = () => "Nearby lanterns · " + light,
        };
        var previous = HostAccess.Current;
        HostAccess.Current = _mod;
        IDisposable h;
        try { h = UiApi.AddSettingsActions(Mod, actions); }
        finally { HostAccess.Current = previous; }
        var row = Assert.Single(SettingsActions.Of(Mod));
        Assert.True(SettingsActions.Run(row, actions.Buttons[0]));
        Assert.Equal(1, ran);
        Assert.False(SettingsActions.Run(row, actions.Buttons[1]));   // it threw: logged to the mod, the menu goes on
        Assert.True(SettingsActions.Enabled(row, actions.Buttons[0]));
        Assert.False(SettingsActions.Enabled(row, actions.Buttons[1])); // a throwing Enabled disables the button
        Assert.Equal("Nearby lanterns · Warm amber", SettingsActions.Status(row));
        Assert.True(Altars().HasActions);
        h.Dispose();
        h.Dispose();
        Assert.Empty(SettingsActions.Of(Mod));
        HostAccess.Current = _mod;
        try { UiApi.AddSettingsActions(Mod, actions); }
        finally { HostAccess.Current = previous; }
        _mod.Retire();                                                   // the mod unloads: its rows go
        Assert.Empty(SettingsActions.Of(Mod));
        Assert.Throws<ArgumentException>(() => UiApi.AddSettingsActions(" ", actions));
        Assert.Throws<ArgumentNullException>(() => new UiSettingsAction("x", null!));
    }

    [Fact]
    public void An_action_row_reads_its_buttons_once_and_refuses_a_null_button()
    {
        // the page draws a snapshot: a list the mod changes later (from any thread) cannot fault the Settings page
        var list = new List<UiSettingsAction> { new("Relight", () => { }), new("Restore", () => { }) };
        using var h = UiApi.AddSettingsActions(Mod, new UiSettingsActions { Buttons = list });
        list.Clear();
        var row = Assert.Single(SettingsActions.Of(Mod));
        Assert.Equal(["Relight", "Restore"], row.Buttons.Select(b => b.Label));
        Assert.Throws<ArgumentException>(() => UiApi.AddSettingsActions(Mod, new UiSettingsActions { Buttons = [null!] }));
        Assert.Throws<ArgumentException>(() => UiApi.AddSettingsActions(Mod, new UiSettingsActions { Buttons = null! }));
        Assert.Single(SettingsActions.Of(Mod));
    }

    [Fact]
    public void A_failing_callback_is_logged_once_and_the_row_shows_an_error()
    {
        var backend = (FakeUiTable.Backend)Backend.Current;
        int enabledCalls = 0, statusCalls = 0, clicks = 0;
        var actions = new UiSettingsActions
        {
            Buttons =
            [
                new("Relight", () => { clicks++; throw new InvalidOperationException("relight broke"); })
                {
                    Enabled = () => { enabledCalls++; throw new InvalidOperationException("enabled broke"); },
                },
                new("Restore", () => { }),
            ],
            Status = () => { statusCalls++; throw new InvalidOperationException("status broke"); },
        };
        var previous = HostAccess.Current;
        HostAccess.Current = _mod;
        try { UiApi.AddSettingsActions(Mod, actions); }
        finally { HostAccess.Current = previous; }
        var row = Assert.Single(SettingsActions.Of(Mod));
        Assert.Null(SettingsActions.ErrorOf(row));
        for (var frame = 0; frame < 10; frame++)
        {
            Assert.False(SettingsActions.Enabled(row, row.Buttons[0]));  // a throwing Enabled: the button disabled
            Assert.True(SettingsActions.Enabled(row, row.Buttons[1]));
            Assert.Null(SettingsActions.Status(row));
        }
        Assert.Equal((1, 1), (enabledCalls, statusCalls));                 // not asked again every frame
        Assert.NotNull(SettingsActions.ErrorOf(row));                      // the row says something went wrong
        Assert.False(SettingsActions.Run(row, row.Buttons[0]));
        Assert.False(SettingsActions.Run(row, row.Buttons[0]));
        Assert.Equal(2, clicks);                                           // each press is the player's: it runs
        int Logged(string what)
        {
            lock (backend.Logs) return backend.Logs.Count(l => l.Contains(what, StringComparison.Ordinal));
        }
        Assert.Equal((1, 1, 1), (Logged("enabled broke"), Logged("status broke"), Logged("relight broke")));  // once each
        Assert.True(SettingsActions.Run(row, row.Buttons[1]));
    }

    [Fact]
    public void An_action_row_added_off_the_tick_thread_still_goes_with_its_mod()
    {
        // off the tick thread the caller is not known (ModContext.CurrentMod is per thread): the row's owner is the mod whose
        // code its callbacks are, so the unload removes it and nothing calls into the unloaded mod
        var actions = new UiSettingsActions { Buttons = [new("Relight", () => { })] };
        Assert.Null(SettingsActions.OwnerOf(actions));                     // the test's lambdas are no mod's code
        using (UiApi.AddSettingsActions(Mod, actions)) Assert.Null(Assert.Single(SettingsActions.Of(Mod)).Owner);
        // a mod that is already gone when its row comes in: refused, nothing left behind
        _mod.Retire();
        Assert.Throws<InvalidOperationException>(() => SettingsActions.Add(Mod, actions, _mod));
        Assert.Empty(SettingsActions.Of(Mod));
    }

    [Fact]
    public void The_shell_hosts_this_page_in_Settings() =>
        Assert.IsType<PageSettings>(KilnShell.Provided(ShellSection.Settings));

    [Fact]
    public void The_page_opens_an_owner_by_target_and_back_goes_to_the_directory()
    {
        var nav = new ShellNav();
        nav.Open(ShellSection.Settings);
        var ctx = new ShellPageContext(nav);
        var page = new PageSettings();
        Assert.True(page.Open("owner:" + Mod, ctx));
        Assert.Equal("owner:" + Mod, nav.Route);
        Assert.Equal(Mod, PageSettings.OwnerOf(nav.Route));
        Assert.True(page.Open("owner:kiln", ctx));                     // another owner: the directory, then it
        Assert.Equal(1, nav.Depth);
        Assert.Equal("owner:kiln", nav.Route);
        Assert.False(page.Open("engine:kiln", ctx));
        Assert.Equal("owner:kiln", nav.Route);                         // not a Settings target: the form stays
        Assert.False(page.Back(ctx));                                  // the shell pops the form
        Assert.Equal(ShellBackStep.Popped, nav.Back(false, false));
        Assert.Equal("", nav.Route);
        Assert.Equal("owner:kiln", nav.Remembered(ShellSection.Settings, ""));  // ... and focuses the row of the owner it showed
        Assert.Null(PageSettings.OwnerOf(""));
        Assert.True(page.Open("owner:" + Mod, ctx));
        Assert.False(page.Open("owner:no-such-mod", ctx));             // an owner that is gone: the directory, not a stale form
        Assert.Equal("", nav.Route);
    }

    [Fact]
    public void Back_with_the_inspector_focused_leaves_the_form_at_once()
    {
        // GitHub kiln#182: the inspector beside the form is where the focus is, not a level: Back never just moves the focus
        var nav = new ShellNav();
        nav.Open(ShellSection.Settings);
        var ctx = new ShellPageContext(nav);
        var page = new PageSettings();
        Assert.True(page.Open("owner:" + Mod, ctx));
        page.Inspected = _file.Id + "/glowStrength";                    // "# Show raw ID" or the exact value may have the focus
        Assert.False(page.Back(ctx));                                   // the shell pops the form
        Assert.Equal("owner:" + Mod, nav.Route);
    }

    [Fact]
    public void An_open_form_is_read_again_after_a_change_a_save_or_a_short_while_not_every_frame()
    {
        var page = new PageSettings();
        var src = SettingsOwners.Source(Mod)!;
        var a = page.FormOwner(src, 1000);
        Assert.Same(a, page.FormOwner(src, 1000 + PageSettings.FormRefreshMs / 2));   // the next frames: as read
        _file.Set("glowStrength", 0.25);                                              // changed elsewhere (the mod, a reload)
        var b = page.FormOwner(src, 1000 + PageSettings.FormRefreshMs);               // seen within FormRefreshMs
        Assert.NotSame(a, b);
        Assert.Equal(0.25, b.Fields.Single(f => f.Key == _file.Id + "/glowStrength").Value);
        page.Editor.Change(new SettingsOwners.Target(), Mod, b.Fields.Single(f => f.Key == _file.Id + "/greeting"), "Hail", false, 1300);
        Assert.Same(b, page.FormOwner(src, 1301));  // a change through another target is not this page's
        page.Editor.Change(page.Target, Mod, b.Fields.Single(f => f.Key == _file.Id + "/greeting"), "Well met!", false, 1302);
        var c = page.FormOwner(src, 1303);                                            // this page's change: at once
        Assert.Equal("Well met!", c.Fields.Single(f => f.Key == _file.Id + "/greeting").Value);
        ConfigScreens.RunCommits();                                                   // the tick saved it: read again
        Assert.NotSame(c, page.FormOwner(src, 1304));
    }

    [Fact]
    public void The_directory_reads_one_owner_a_frame_not_all_of_them()
    {
        var page = new PageSettings();
        var first = page.Owners(0);
        Assert.Equal(["kiln", Mod], first.Select(o => o.Id));
        _file.Set("mapAndCompass.showAltarPins", false);
        // the next frames read one owner each, in turn: the mod's row shows its marker within a frame per owner
        var seen = Enumerable.Range(1, 2).Select(i => page.Owners(i).Single(o => o.Id == Mod).Marker).ToArray();
        Assert.Contains(SettingsMarker.Modified, seen);
    }

    [Fact]
    public void One_definition_says_whether_a_mod_has_anything_in_Settings()
    {
        Assert.True(UiEngine.HasSettingsFor(Mod));                      // a typed config
        Assert.True(UiEngine.HasSettingsFor("kiln"));
        Assert.False(UiEngine.HasSettingsFor("lantern-keeper"));
        Assert.False(UiEngine.HasSettingsFor(""));
        using (UiApi.AddSettingsActions("lantern-keeper", new UiSettingsActions { Buttons = [new("Relight", () => { })] }))
        {
            Assert.True(UiEngine.HasSettingsFor("lantern-keeper"));     // an action row
            Assert.NotNull(SettingsOwners.Source("lantern-keeper"));
        }
        Assert.False(UiEngine.HasSettingsFor("lantern-keeper"));
        Assert.Null(SettingsOwners.Source("lantern-keeper"));
        Assert.DoesNotContain(SettingsOwners.All(), o => o.Id == "lantern-keeper");
    }

    [Fact]
    public void A_mod_Kiln_does_not_know_is_named_in_words_not_by_its_id()
    {
        using var row = UiApi.AddSettingsActions("lantern-keeper", new UiSettingsActions { Buttons = [new("Relight", () => { })] });
        Assert.Equal("Lantern keeper", SettingsOwners.All().Single(o => o.Id == "lantern-keeper").Name);
        Assert.Equal("Flame Altars", SettingsOwners.ModName(Mod));   // the manifest's name wins
    }
}

[Collection(UiSerial.Name)]
public sealed class GameLookSettingsTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "kiln-gamelook-" + Guid.NewGuid().ToString("N"));

    public GameLookSettingsTests() => Directory.CreateDirectory(_dir);

    public void Dispose()
    {
        PlayerLook.ResetForTests();
        try { Directory.Delete(_dir, true); }
        catch (IOException) { }
    }

    [Fact]
    public void Kilnjson_reads_the_text_scale_sounds_motion_and_glyphs_clamped()
    {
        Assert.Equal(LookSettings.Default, PlayerLook.Parse("{\"ui\": {}}"));
        var s = PlayerLook.Parse("""{ "ui": { "text_scale": 1.25, "sounds": false, "reduced_motion": true, "glyphs": "PlayStation" } }""");
        Assert.Equal((1.2f, false, true, "playstation"), (s.TextScale, s.Sounds, s.ReducedMotion, s.Glyphs));
        s = PlayerLook.Parse("""{ "ui": { "text_scale": 9, "sounds": "no", "glyphs": "gamecube" } }""");
        Assert.Equal((1.4f, true, "auto"), (s.TextScale, s.Sounds, s.Glyphs));
        Assert.Equal(0.8f, LookSettings.TextScaleOf(0.1f));
        Assert.Equal(1f, LookSettings.TextScaleOf(float.NaN));
        Assert.Equal(UiGlyphFamily.Switch, (LookSettings.Default with { Glyphs = "switch" }).GlyphFamily);
    }

    [Fact]
    public void A_change_that_waits_for_its_save_is_written_when_a_mod_unloads_or_the_game_quits()
    {
        var path = Path.Combine(_dir, "kiln.json");
        PlayerLook.PathOverride = path;
        PlayerLook.Change(LookSettings.Default with { TextScale = 1.2f });   // saved half a second later by a worker
        PlayerLook.FlushSave();                                              // UiEngine.Retire: now
        Assert.Contains("\"text_scale\": 1.2", File.ReadAllText(path));
        Assert.Equal(1.2f, PlayerLook.Read(path).TextScale);
        PlayerLook.FlushSave();                                              // nothing waits: nothing written
    }

    [Fact]
    public void Kilnjson_gets_the_new_keys_only_once_one_is_set()
    {
        const string file = """
            {
              // Kiln
              "ui": { "look": "game", "theme": "", "background": 0.55, "opacity": 1, "scale": 1 }
            }
            """;
        Assert.Equal(file, PlayerLook.Splice(file, LookSettings.Default));  // nothing new set: the file as it was
        var text = PlayerLook.Splice(file, LookSettings.Default with { TextScale = 1.2f, ReducedMotion = true });
        Assert.Contains("// Kiln", text);
        Assert.Contains("\"text_scale\": 1.2", text);
        Assert.Contains("\"reduced_motion\": true", text);
        Assert.DoesNotContain("\"sounds\"", text);
        Assert.DoesNotContain("\"glyphs\"", text);
        var back = PlayerLook.Parse(text);
        Assert.Equal((1.2f, true), (back.TextScale, back.ReducedMotion));
        // back to the default: the key the file has keeps its place with the default value
        text = PlayerLook.Splice(text, LookSettings.Default);
        Assert.Contains("\"text_scale\": 1", text);
        Assert.Contains("\"reduced_motion\": false", text);
        Assert.Equal(LookSettings.Default, PlayerLook.Parse(text));
    }
}

// Back inside an owner's form, on top of the Kiln shell's own hold (UiWidgets.HeldBack: a game-look widget that had the press):
// the exact value being typed (Esc cancels only the edit), then the form (the directory; the inspector having the focus is no
// level: GitHub kiln#182), then the shell closes from the directory. The real UiDraw wrapper over a fake
// kiln.ui.widgets text field that answers the result bits the test scripts; ShellKeys.Press and the page's Back as
// KilnShell.Input and DoBack run them.
[Collection(UiSerial.Name)]
public sealed unsafe class BackOrderTests : IDisposable
{
    private static uint _answer;

    [System.Runtime.InteropServices.UnmanagedCallersOnly(CallConvs = [typeof(System.Runtime.CompilerServices.CallConvCdecl)])]
    private static uint TextField(NativeStr id, NativeStr label, byte* buf, nuint cap, NativeStr placeholder, uint flags, NativeStr error) =>
        _answer;

    private readonly IKilnBackend _previous;
    private readonly WidgetsNative.Table* _table;
    private readonly UiDraw _ui = new();

    public BackOrderTests()
    {
        _previous = Backend.Current;
        FakeUiTable.Install();
        _table = (WidgetsNative.Table*)System.Runtime.InteropServices.NativeMemory.AllocZeroed((nuint)sizeof(WidgetsNative.Table));
        _table->Header = new ServiceHeader { Size = (uint)sizeof(WidgetsNative.Table), Version = 1 };
        _table->TextField = &TextField;
        FakeUiTable.Other[WidgetsNative.Service] = (nint)_table;
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        _ui.Frame.Number = 5000;  // past any frame another test noted widgets in
    }

    public void Dispose()
    {
        Backend.Current = _previous;
        UiNative.ResetForTests();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        FakeUiTable.Free();
        System.Runtime.InteropServices.NativeMemory.Free(_table);
    }

    // One frame with Esc: the inspector's exact-value field answers `answer`, then the shell's keys and Back as it runs them
    private ShellBackStep Esc(ShellNav nav, ShellPageContext ctx, PageSettings page, uint answer)
    {
        _ui.Frame.Number++;
        _answer = answer;
        var exact = "250";
        _ui.TextBox("##exact", ref exact, "", 32);
        var (back, _) = ShellKeys.Press(_ui.FrameNumber, pageHolds: false, pageHeld: false, modal: false, claimed: true, gameDialogWas: false,
            escape: true, padB: false, backClicked: false, queued: 0, lb: false, rb: false, stepClicked: false);
        return back ? nav.Back(modalTookIt: false, pageTookIt: page.Back(ctx)) : ShellBackStep.None;
    }

    [Fact]
    public void Esc_goes_from_the_exact_value_to_the_form_then_the_directory_then_closes()
    {
        var nav = new ShellNav();
        nav.Open(ShellSection.Settings);
        var ctx = new ShellPageContext(nav);
        var page = new PageSettings();
        nav.Push("owner:kiln");
        page.Inspected = "look.size";                         // the exact value's field has the focus
        _ui.Frame.Number++;
        _answer = WidgetsNative.Active | WidgetsNative.Focused;
        var typed = "250";
        _ui.TextBox("##exact", ref typed, "", 32);              // being typed in
        Assert.Equal(ShellBackStep.None, Esc(nav, ctx, page, WidgetsNative.Cancelled | WidgetsNative.Focused));  // the edit only
        Assert.Equal("owner:kiln", nav.Route);
        // the inspector still has the focus: where the focus is, is no level (GitHub kiln#182), the form is
        Assert.Equal(ShellBackStep.Popped, Esc(nav, ctx, page, WidgetsNative.Focused)); // the form: the directory
        Assert.Equal("", nav.Route);
        Assert.Equal(ShellBackStep.Close, Esc(nav, ctx, page, 0));                      // the directory: the shell closes
    }
}

/// <summary>Reset to defaults asks Kiln's confirmation in the shell (plate 11's words); the form's bar asks only where no Kiln
/// surface is open.</summary>
[Collection(UiSerial.Name)]
public sealed class ResetAsksTests : IDisposable
{
    private readonly IKilnBackend _previous = Backend.Current;

    public ResetAsksTests()
    {
        FakeUiTable.Install();
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        ConfirmPanel.ResetForTests();
    }

    public void Dispose()
    {
        ConfirmPanel.ResetForTests();
        Backend.Current = _previous;
        UiNative.ResetForTests();
        FakeUiTable.Free();
    }

    [Fact]
    public void ResetAsksInTheShellAndRunsOnlyOnTheAction()
    {
        ConfirmPanel.Observe(ConfirmHost.Shell, shellOpen: true);
        var page = new PageSettings();
        var reset = 0;
        page.AskReset("Flame Altars", () => reset++);
        Assert.False(page.AsksResetInBar);
        Assert.Equal("Reset Flame Altars settings?", ConfirmPanel.Current!.Question.Title);
        ConfirmPanel.Choose(false);
        Assert.Equal(0, reset);
        page.AskReset("Flame Altars", () => reset++);
        Assert.NotNull(ConfirmPanel.Current);  // the panel shows it (as its frame does), then the player answers
        ConfirmPanel.Choose(true);
        Assert.Equal(1, reset);
    }

    [Fact]
    public void WithoutAKilnSurfaceTheFormsBarAsks()
    {
        var page = new PageSettings();
        var reset = 0;
        page.AskReset("Flame Altars", () => reset++);
        Assert.True(page.AsksResetInBar);
        Assert.Equal(0, reset);
    }
}
