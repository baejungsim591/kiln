// Made by tools/docs-site/snippets.py from docs/kiln/modding/game-look-ui.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_modding_game_look_ui_1
{
    using static DocSnippets.docs_modding_game_look_ui_1.Stubs;
    internal static class Stubs
    {
        public static void Draw(UiDraw ui) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 65 "docs/kiln/modding/game-look-ui.md"
var tools = Ui.Window("Lantern tools", Draw, new UiWindowOptions
{
    Width = 520, Height = 380,
    Backdrop = false,   // keep the world sharp: the player works beside this window
});
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_2
{
    using static DocSnippets.docs_modding_game_look_ui_2.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 102 "docs/kiln/modding/game-look-ui.md"
var s = UiGameLook.Scale.Scale;                               // pixels per UI unit
var pad = UiGameLook.Tokens.Metric(UiMetric.PanelPadding) * s; // 32 units in pixels
var (x, y) = (ui.Cursor.ScreenX, ui.Cursor.ScreenY);            // drawing calls take screen pixels
ui.DrawRect(UiLayer.Window, x, y, x + 300 * s, y + 49 * s, UiGameLook.Tokens[UiToken.Panel]);
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_3
{
    using static DocSnippets.docs_modding_game_look_ui_3.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            bool _plain = false;
#line 146 "docs/kiln/modding/game-look-ui.md"
var frost = new UiTokenOverride()
    .SetColor(UiToken.Gold, Color.FromRgba(0x93cddbff))   // a frost-blue focus outline
    .SetMetric(UiMetric.ButtonHeight, 40);
using (ui.TokenOverride(frost))
{
    ui.Text("Frost tools");
}
using (ui.TokenLook())
{
    ui.Checkbox("Plain ImGui, game look", ref _plain);
}
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_4
{
    using static DocSnippets.docs_modding_game_look_ui_4.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 187 "docs/kiln/modding/game-look-ui.md"
var c = ui.Cursor;
ui.StyledText(c.ScreenX, c.ScreenY, "LANTERNS", GameTextStyle.UiCaption);
var (w, h) = ui.MeasureStyledText("LANTERNS", GameTextStyle.UiCaption);
ui.StyledText(c.ScreenX, c.ScreenY + h + 4 * ui.Scale, "Moon white", GameTextStyle.UiBody);
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_5
{
    using static DocSnippets.docs_modding_game_look_ui_5.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static float x0 => default!;
        public static float y0 => default!;
        public static float x1 => default!;
        public static float y1 => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 215 "docs/kiln/modding/game-look-ui.md"
var frame = UiGameLook.Art(UiArt.FrameFull);
var t = UiGameLook.Tokens;
ui.DrawRect(UiLayer.Window, x0, y0, x1, y1, t[UiToken.Panel]);                    // the surface, always
if (frame is null || !ui.NineSlice(frame, x0, y0, x1, y1, t[UiToken.Trim]))
    ui.DrawRect(UiLayer.Window, x0, y0, x1, y1, t[UiToken.Edge], 0, 2 * ui.Scale);  // the flat fallback: an outline
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_6
{
    using static DocSnippets.docs_modding_game_look_ui_6.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static bool _changed => default!;
        public static void Relight() { }
        public static void Restore() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 271 "docs/kiln/modding/game-look-ui.md"
if (ui.ActionButton("Apply to lanterns")) Relight();
ui.SameLine();
if (ui.ActionButton("Restore", UiButtonKind.Secondary, new() { Disabled = !_changed })) Restore();
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_7
{
    using static DocSnippets.docs_modding_game_look_ui_7.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static void Save() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            bool _atDusk = true, _mineOnly = false;
#line 282 "docs/kiln/modding/game-look-ui.md"
if (ui.Toggle("Light the lanterns at dusk", ref _atDusk)) Save();
if (ui.CheckOption("Only my lanterns", ref _mineOnly)) Save();
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_8
{
    using static DocSnippets.docs_modding_game_look_ui_8.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static void Preview(float radius) { }
        public static void Save() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            float _radius = 24;
#line 302 "docs/kiln/modding/game-look-ui.md"
if (ui.ValueSlider("Radius", ref _radius, 4, 64, 1, "%.0f m")) Preview(_radius);
if (ui.LastWidget.GestureEnd) Save();   // the drag ended: one save, one Undo step
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_9
{
    using static DocSnippets.docs_modding_game_look_ui_9.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
    }
    public sealed record SetWorkers(int Count);
    public static class Server { public static void Send(object message) { } }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            float _workers = 0;
#line 312 "docs/kiln/modding/game-look-ui.md"
ui.ValueSlider("Workers", ref _workers, 0, 20, 1);
if (ui.LastWidget.Committed) Server.Send(new SetWorkers((int)_workers));   // once, when the player is done
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_11
{
    using static DocSnippets.docs_modding_game_look_ui_11.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static string[] Lights => default!;
        public static void Save() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            int _light = 0;
#line 337 "docs/kiln/modding/game-look-ui.md"
if (ui.Dropdown("Light", ref _light, Lights)) Save();
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_12
{
    using static DocSnippets.docs_modding_game_look_ui_12.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static UiScrollList _list => default!;
        public static void Save() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            string _greeting = "", _term = "";
#line 352 "docs/kiln/modding/game-look-ui.md"
if (ui.TextBox("Greeting", ref _greeting, "Welcome, Flameborn", 80)) Save();
if (ui.SearchField("##find", ref _term, "Search lanterns")) _list.ScrollToTop();
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_13
{
    using static DocSnippets.docs_modding_game_look_ui_13.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static UiScrollList _list => default!;
        public static string[] Tabs => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            int _tab = 0;
#line 362 "docs/kiln/modding/game-look-ui.md"
if (ui.TabStrip("lantern-tabs", Tabs, ref _tab)) _list.ScrollToTop();
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_14
{
    using static DocSnippets.docs_modding_game_look_ui_14.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 373 "docs/kiln/modding/game-look-ui.md"
ui.SectionDivider("Installation", "3 lanterns");
_ = ui.ValueRow("Placed", "12 November");
_ = ui.StateBadge("Needs restart", UiTone.Warn);
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_15
{
    using static DocSnippets.docs_modding_game_look_ui_15.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 384 "docs/kiln/modding/game-look-ui.md"
ui.ActionButton("Relight", UiButtonKind.Secondary);
_ = ui.InfoTip("Lights every lantern near you again with your chosen light.");
_ = ui.InfoLine("Changes apply as you make them.");
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_16
{
    using static DocSnippets.docs_modding_game_look_ui_16.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static void Save() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            float _radius = 24;
#line 394 "docs/kiln/modding/game-look-ui.md"
ui.ValueSlider("Radius", ref _radius, 4, 64, 1, "%.0f m");
_ = ui.InfoTip("How far the lanterns reach.");
if (ui.LastWidget.Committed) Save();        // still the slider's
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_17
{
    using static DocSnippets.docs_modding_game_look_ui_17.Stubs;
    internal static class Stubs
    {
        public static UiWindow? _window => default!;
    }
    public sealed partial class Snippet : Mod
    {
#line 416 "docs/kiln/modding/game-look-ui.md"
private static readonly UiHint[] Foot =
[
    new(UiHintAction.Confirm, "Select"),
    new(UiHintAction.Previous, ""), new(UiHintAction.Next, "Tabs"),
    new(UiHintAction.Back, "Back"),
];

private void DrawFoot(UiDraw ui)
{
    if (ui.HintBar(Foot) == 3) _window?.Hide();   // "Back" clicked with the mouse
}
#line default
    }
}

namespace DocSnippets.docs_modding_game_look_ui_18
{
    using static DocSnippets.docs_modding_game_look_ui_18.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static void LightAll() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 435 "docs/kiln/modding/game-look-ui.md"
var (x, y) = (ui.Cursor.ScreenX, ui.Cursor.ScreenY);
ui.PlaceNextWidget(x, y, x + 220 * ui.Scale, y + 49 * ui.Scale);
if (ui.ActionButton("Light all")) LightAll();
if (ui.LastWidget.Focused) ui.FocusRing(x - 4, y - 4, x + 224 * ui.Scale, y + 53 * ui.Scale);
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_19
{
    using static DocSnippets.docs_modding_game_look_ui_19.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 451 "docs/kiln/modding/game-look-ui.md"
if (ui.BeginGamePanel("details", UiPanelStyle.Framed, 520, 0))
{
    ui.SectionDivider("Lantern");
    _ = ui.ValueRow("Light", "Moon white");
    ui.EndGamePanel();
}
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_20
{
    public sealed record Lantern(string Name, string Place, string Light, bool Lit);
    public sealed partial class Snippet : Mod
    {
#line 477 "docs/kiln/modding/game-look-ui.md"
private readonly UiScrollList _list = new();

private void DrawList(UiDraw ui, IReadOnlyList<Lantern> lanterns)
{
    if (!_list.Begin(ui, "lanterns", lanterns.Count, 82)) return;
    foreach (var i in _list.Visible)
    {
        var l = lanterns[i];
        var row = new UiRowContent { Title = l.Name, Subtitle = l.Place, Trailing = l.Light, Badge = l.Lit ? "On" : "Off",
                                     Tone = l.Lit ? UiTone.Ok : UiTone.Neutral };
        if (ui.ListRow("lantern" + i, row, new() { Selected = i == _list.Selected })) _list.Selected = i;
    }
    _list.End();
}
#line default
    }
}

namespace DocSnippets.docs_modding_game_look_ui_21
{
    using static DocSnippets.docs_modding_game_look_ui_21.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static UiScrollList _list => default!;
        public static List<StockRow> rows => default!;
    }
    public sealed record StockRow(string? Group, int Count, UiRowContent Content);
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 502 "docs/kiln/modding/game-look-ui.md"
_list.SetCaptions(rows.Select((r, i) => (r, i)).Where(x => x.r.Group is not null).Select(x => x.i));
if (_list.Begin(ui, "stock", rows.Count, 60))
{
    foreach (var i in _list.Visible)
        if (_list.IsCaption(i)) ui.ListCaption(rows[i].Group!, rows[i].Count.ToString());
        else if (ui.ListRow("stock" + i, rows[i].Content, new() { Selected = i == _list.Selected })) _list.Selected = i;
    _list.End();
}
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_22
{
    using static DocSnippets.docs_modding_game_look_ui_22.Stubs;
    internal static class Stubs
    {
        public static UiDraw ui => default!;
        public static ItemId _fuel => default!;
        public static void Open() { }
        public static void PickFuel() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 521 "docs/kiln/modding/game-look-ui.md"
if (ui.Card("world", new UiCardContent { Caption = "World", Title = "Springlands", Subtitle = "4 players" })) Open();
if (ui.ItemSlotTile("fuel", Ui.ItemImage(_fuel), Color.FromRgba(0x78a1dbff))) PickFuel();
_ = ui.Meter("lit", 0.5f, "3 / 6");
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_23
{
#line 529 "docs/kiln/modding/game-look-ui.md"
public sealed class LanternKeeperMod : Mod
{
    private static readonly string[] Lights = ["Moon white", "Ember", "Frost"];
    private static readonly UiHint[] Foot = [new(UiHintAction.Confirm, "Select"), new(UiHintAction.Back, "Close")];

    private UiWindow? _window;
    private bool _atDusk = true;
    private float _radius = 24;
    private int _light;

    public override void OnLoad()
    {
        if (!Ui.Available) return;   // a dedicated server: no UI
        _window = Ui.Window("Lantern Keeper", Draw, new UiWindowOptions { Width = 560, Height = 420, StartOpen = false });
        KeyBindings.Register("lanterns.window", "F8", () => _window?.Toggle(), "Lantern Keeper window", "Lantern Keeper");
    }

    private void Draw(UiDraw ui)
    {
        if (!UiWidgets.Available)
        {
            // an older kiln-ui.dll: the same settings with plain ImGui
            ui.Checkbox("Light the lanterns at dusk", ref _atDusk);
            ui.Slider("Radius", ref _radius, 4, 64);
            if (ui.Button("Apply to lanterns")) Relight();
            return;
        }
        ui.SectionDivider("Lanterns", $"{_radius:0} m");
        ui.Toggle("Light the lanterns at dusk", ref _atDusk);
        ui.ValueSlider("Radius", ref _radius, 4, 64, 1, "%.0f m");
        ui.Dropdown("Light", ref _light, Lights);
        ui.Spacing();
        if (ui.ActionButton("Apply to lanterns")) Relight();
        ui.SameLine();
        if (ui.ActionButton("Close", UiButtonKind.Secondary)) _window?.Hide();
        if (ui.HintBar(Foot) == 1) _window?.Hide();
    }

    private void Relight() => Hud.Toast($"Lanterns relit: {Lights[_light]}", ToastKind.Success);   // any thread
}
#line default
}

namespace DocSnippets.docs_modding_game_look_ui_25
{
    using static DocSnippets.docs_modding_game_look_ui_25.Stubs;
    internal static class Stubs
    {
        public static bool _changed => default!;
        public static string _lightName => default!;
        public static void Relight() { }
        public static void Restore() { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
            IDisposable? _actions;
#line 715 "docs/kiln/modding/game-look-ui.md"
_actions = Ui.AddSettingsActions("lantern-keeper", new UiSettingsActions
{
    Description = "Relight the nearby lanterns with your chosen light.",
    Buttons =
    [
        new UiSettingsAction("Apply to lanterns", Relight) { Kind = UiButtonKind.Primary },
        new UiSettingsAction("Restore lanterns", Restore) { Enabled = () => _changed },
    ],
    Status = () => $"Nearby lanterns · {_lightName}",
});
#line default
        }
    }
}

namespace DocSnippets.docs_modding_game_look_ui_26
{
    using Kiln;
#line 773 "docs/kiln/modding/game-look-ui.md"


public sealed class LanternKeeper : Mod
{
    private UiMenuSectionHandle? _lanterns;
    private readonly UiScrollList _list = new();
    private string[] _names = [];
    private int _unlit;

    public override void OnLoad()
    {
        _lanterns = Ui.AddMenuSection("lantern-keeper", new UiMenuSection
        {
            Title = "Lanterns",
            Draw = DrawLanterns,
            Badge = () => _unlit,
            Hints = () => [new UiHint(UiHintAction.Alt, "Relight all", "R")],
            Back = page =>
            {
                if (page.Route.Length == 0) return false;  // the root: the menu's own Back
                page.PopToRoot();                          // a lantern's detail: back to the list
                return true;
            },
            // Ui.OpenMenuSection("lantern-keeper", target: "lantern:3")
            Open = target => target.StartsWith("lantern:", StringComparison.Ordinal),
        });
        if (!_lanterns.Added) Log.Warn(_lanterns.RefusedReason!);
    }

    private void DrawLanterns(UiDraw ui, UiMenuPageContext page)
    {
        ui.SectionDivider("Lanterns", $"{_names.Length}");
        if (ui.ActionButton("Relight all", UiButtonKind.Primary)) Context.Scheduler.Post(RelightAll);
        if (_list.Begin(ui, "##lanterns", _names.Length, 64))
        {
            foreach (var i in _list.Visible)
            {
                if (page.WantsFocus("lantern:" + i)) ui.FocusKeyboardHere();
                if (ui.ListRow("##lantern" + i, new UiRowContent { Title = _names[i], Chevron = true }))
                    page.Push("lantern/" + i);
                if (ui.LastItem.Focused) page.Focused("lantern:" + i);
            }
            _list.End();
        }
    }

    private void RelightAll() { /* tick thread: world changes */ }

    public override void OnUnload() => _lanterns?.Dispose();  // also done for you when the mod unloads
}
#line default
}
