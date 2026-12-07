// SPDX-License-Identifier: MIT
// The Kiln shell's Keys, Server, Conflicts and Tools pages without a game (lane C4: SystemPages.cs, PageKeys*.cs,
// PageServer*.cs, PageConflicts*.cs, PageTools*.cs): the split of plates 03-06, word wrapping and names in words, the Keys
// page's groups, columns, clashes and its capture's rules (and that Escape during a capture cancels only the capture: the
// shell stays where it is), the Server page's view of the network's facts, the Gate's records read from a registry report,
// kiln.log's lines and the hooks report.
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033 // the redesign's experimental surface

namespace Kiln.SystemPagesTests;

public sealed class SplitAndTextTests
{
    [Fact]
    public void TheSplitIsThePlatesAt1080p()
    {
        // the shell's work area at 1920x1080 (356..1848, 154..958): the book 356..1277, the inspector 1299..1848 (plates 03-06)
        var s = SystemSplit.Of(new PageRect(356, 154, 1492, 804), 1);
        Assert.Equal(new PageRect(356, 154, 921, 804), s.Book);
        Assert.Equal(new PageRect(1299, 154, 549, 804), s.Info);
        var k = SystemSplit.Of(new PageRect(712, 308, 2984, 1608), 2);  // 4K: twice the pixels
        Assert.Equal(1842, k.Book.Width);
        Assert.Equal(k.Book.Right + 44, k.Info.X);
    }

    private static float Width(string s) => s.Length * 10;

    [Fact]
    public void WrapBreaksAtSpacesAndKeepsNewLines()
    {
        Assert.Equal(["one two", "three"], TextFit.Wrap("one two three", 75, Width));
        Assert.Equal(["a", "", "b c"], TextFit.Wrap("a\n\nb c", 100, Width));
        // a word wider than the line alone on its line, cut
        var lines = TextFit.Wrap("x supercalifragilistic y", 80, Width);
        Assert.Equal("x", lines[0]);
        Assert.EndsWith("…", lines[1]);
        Assert.True(Width(lines[1]) <= 80);
    }

    [Fact]
    public void EllipsizeCutsToTheWidth()
    {
        Assert.Equal("short", TextFit.Ellipsize("short", 100, Width));
        var cut = TextFit.Ellipsize("a rather long name", 80, Width);
        Assert.EndsWith("…", cut);
        Assert.True(Width(cut) <= 80);
        Assert.Equal("…", TextFit.Ellipsize("abcdef", 5, Width));
    }

    [Fact]
    public void AParagraphTakesTheLinesThatFit()
    {
        // the Keys inspector's text stays over its buttons (at a 150 % Kiln size "# Show raw ID" ran over its third and fourth
        // lines): a line of 24 units is 28.8 high (the face's 1.2 em), the next one 32.64 under it (a 1.36 line gap)
        var d = new SystemDraw { S = 1 };
        Assert.Equal(0, d.LinesIn(28, GameTextStyle.UiBody, 24, 1.36f));
        Assert.Equal(0, d.LinesIn(-50, GameTextStyle.UiBody, 24, 1.36f));
        Assert.Equal(1, d.LinesIn(28.81f, GameTextStyle.UiBody, 24, 1.36f));
        Assert.Equal(1, d.LinesIn(28.8f + 32.6f, GameTextStyle.UiBody, 24, 1.36f));
        Assert.Equal(2, d.LinesIn(28.8f + 32.65f, GameTextStyle.UiBody, 24, 1.36f));
        Assert.Equal(4, d.LinesIn(28.8f + 3 * 32.64f + 1, GameTextStyle.UiBody, 24, 1.36f));
        var large = new SystemDraw { S = 1.5f };
        Assert.Equal(1, large.LinesIn(28.8f + 32.65f, GameTextStyle.UiBody, 24, 1.36f));
        Assert.Equal(2, large.LinesIn((28.8f + 32.65f) * 1.5f, GameTextStyle.UiBody, 24, 1.36f));
    }

    [Fact]
    public void TheInspectorsFootStaysInsideItsPanelsPadding()
    {
        // a framed panel (kiln.ui.widgets' panel_begin) is an ImGui child with the panel padding and no NoScrollbar: an item
        // nearer its bottom edge than that padding makes the panel scroll (a scrollbar shows, and the focus scrolls the
        // panel's items away from what the page draws at fixed places)
        Assert.True(SystemDraw.InfoFoot > UiGameLook.Tokens.Metric(UiMetric.PanelPadding));
    }

    [Theory]
    [InlineData("maxStack", "Max stack")]
    [InlineData("build_radius", "Build radius")]
    [InlineData("game:wood_logs", "Wood logs")]
    [InlineData("kiln.devtools.status", "Status")]
    [InlineData("altarsPerFlameLevel", "Altars per flame level")]
    [InlineData("UIScale", "UI scale")]
    [InlineData("tier2Cap", "Tier2 cap")]
    [InlineData("", "")]
    public void CodeNamesReadAsWords(string code, string words) => Assert.Equal(words, TextFit.Humanize(code));
}

public sealed class KeysModelTests
{
    private static readonly KeyChord F6 = KeyChord.Parse("F6"), G = KeyChord.Parse("G"), PadX = KeyChord.Parse("Pad:X");

    private static IReadOnlyList<KeyGroup> Sample(bool pinEnabled = true) => KeysModel.Build(
    [
        ("hearth.ledger", "Open settlement ledger", "Hearth & Home", F6, F6, true),
        ("altars.ledger", "Open altar ledger", "Flame Altars", F6, F6, true),
        ("altars.pin", "altars.pin", "Flame Altars", PadX, G, pinEnabled),
        ("kiln.creative", "Open the creative menu", "Kiln", KeyChord.Parse("F7"), KeyChord.Parse("F7"), true),
    ], KeyChord.Parse("Insert"), "Kiln", "Open Kiln menu");

    [Fact]
    public void KilnComesFirstWithTheMenusKeyThenOwnersByName()
    {
        var g = Sample();
        Assert.Equal(["Kiln", "Flame Altars", "Hearth & Home"], g.Select(x => x.Name));
        Assert.True(g[0].Actions[0].Menu);
        Assert.Equal(KeyBindings.MenuId, g[0].Actions[0].Id);
        Assert.Equal("Open the creative menu", g[0].Actions[1].Name);
        // registration order inside an owner
        Assert.Equal(["altars.ledger", "altars.pin"], g[1].Actions.Select(a => a.Id));
    }

    [Fact]
    public void AnActionWithoutADescriptionIsItsIdInWords()
    {
        var pin = Sample()[1].Actions[1];
        Assert.Equal("Pin", pin.Name);
        Assert.Equal("Toggle window", KeysModel.NameOf("mymod.toggle_window", null));
        Assert.Equal("Open the map", KeysModel.NameOf("x.map", " Open the map "));
    }

    [Fact]
    public void TheSearchKeepsTheModsWhoseNameHasTheTermWithAllTheirBindings()
    {
        var g = Sample();  // Kiln, Flame Altars, Hearth & Home
        // any case, anywhere in the name; the mod's bindings come whole and the page's order stays
        Assert.Equal(["Flame Altars"], KeysModel.Filter(g, "altars").Select(x => x.Name));
        Assert.Equal(["Flame Altars"], KeysModel.Filter(g, "FLAME").Select(x => x.Name));
        Assert.Equal(["Flame Altars", "Hearth & Home"], KeysModel.Filter(g, "ar").Select(x => x.Name));
        Assert.Equal(["altars.ledger", "altars.pin"], KeysModel.Filter(g, "flame")[0].Actions.Select(a => a.Id));
        Assert.Equal(["Kiln"], KeysModel.Filter(g, "kiln").Select(x => x.Name));
        Assert.Equal(["Hearth & Home"], KeysModel.Filter(g, "  & home ").Select(x => x.Name));  // blanks around the term do not count
        Assert.Empty(KeysModel.Filter(g, "nothing"));
    }

    [Fact]
    public void TheSearchMatchesTheModsNameNotItsBindingsNorTheirIds()
    {
        var g = Sample();
        Assert.Empty(KeysModel.Filter(g, "ledger"));       // a binding's name
        Assert.Empty(KeysModel.Filter(g, "altars.pin"));   // a binding's id
        Assert.Empty(KeysModel.Filter(g, "Open Kiln menu"));
    }

    [Fact]
    public void AnEmptySearchShowsEveryMod()
    {
        var g = Sample();
        Assert.Same(g, KeysModel.Filter(g, ""));
        Assert.Same(g, KeysModel.Filter(g, null));
        Assert.Same(g, KeysModel.Filter(g, "   "));
    }

    [Fact]
    public void TheSearchIsTheSameInEveryCulture()
    {
        // an upper-case term and a Turkish culture: "KILN" still finds Kiln (a culture's own i / I rules do not decide it)
        var was = System.Globalization.CultureInfo.CurrentCulture;
        System.Globalization.CultureInfo.CurrentCulture = new System.Globalization.CultureInfo("tr-TR");
        try
        {
            Assert.Equal(["Kiln"], KeysModel.Filter(Sample(), "KILN").Select(x => x.Name));
        }
        finally
        {
            System.Globalization.CultureInfo.CurrentCulture = was;
        }
    }

    [Fact]
    public void AKeyShowsInItsDevicesColumnAndTheOtherReadsUnbound()
    {
        var g = Sample();
        var ledger = g[1].Actions[0];
        var pin = g[1].Actions[1];
        Assert.Equal(F6, ledger.On(KeyDevice.Keyboard));
        Assert.True(ledger.On(KeyDevice.Controller).IsNone);
        Assert.Equal(PadX, pin.On(KeyDevice.Controller));
        Assert.True(pin.On(KeyDevice.Keyboard).IsNone);
        Assert.True(pin.Changed);
        // the menu's own key is never a controller button
        Assert.False(g[0].Actions[0].Accepts(KeyDevice.Controller));
        Assert.True(g[0].Actions[0].Accepts(KeyDevice.Keyboard));
    }

    [Fact]
    public void TwoActionsOnOneKeyClashAndBothAreListed()
    {
        var g = Sample();
        var clashes = KeysModel.Clashes(g);
        Assert.Single(clashes);
        Assert.Equal(["hearth.ledger", "altars.ledger"], clashes[F6].Select(a => a.Id).Order().Reverse());
        var ledger = g[1].Actions[0];
        Assert.Equal("hearth.ledger", Assert.Single(KeysModel.SharedWith(ledger, clashes)).Id);
        Assert.Empty(KeysModel.SharedWith(g[1].Actions[1], clashes));
    }

    [Fact]
    public void ASwitchedOffBindingAndNoKeyNeverClash()
    {
        var rows = new (string, string, string, KeyChord, KeyChord, bool)[]
        {
            ("a", "A", "M", G, G, true), ("b", "B", "M", G, G, false), ("c", "C", "M", KeyChord.None, G, true), ("d", "D", "M", KeyChord.None, G, true),
        };
        Assert.Empty(KeysModel.Clashes(KeysModel.Build(rows, KeyChord.Parse("Insert"), "Kiln", "Menu")));
    }

    [Fact]
    public void ABindingRowIsItsCellsAndASmallMargin()
    {
        // HadToRegister 12-01: a row was 76 units around 44-unit cells; now the Settings rows' sizes (0.2.0-dev.32.3): 48 for
        // one line, 62 with "Shared binding" under the name, the text scale growing the rows and not the cells
        Assert.Equal(48, PageKeys.RowHeightUnits(false));
        Assert.True(PageKeys.RowHeightUnits(false) <= 76 * 0.65f);   // at least 35 % lower than before
        Assert.Equal(62, PageKeys.RowHeightUnits(true));
        Assert.Equal(48 * 1.4f, PageKeys.RowHeightUnits(false, 1.4f), 3);
        Assert.Equal(PageSettings.FieldRow, PageKeys.RowUnits);
        Assert.Equal(PageSettings.ControlRow, PageKeys.CellUnits);
        // the cells keep a margin over and under them, a controller glyph fits its cell
        Assert.True(PageKeys.CellUnits + 2 * 6 <= PageKeys.RowUnits);
        Assert.True(PageKeys.GlyphUnits + 2 * 4 <= PageKeys.CellUnits);
        // an owner's caption sits closer over its rows than before (26 over, 12 under)
        Assert.True(PageKeys.CaptionOver < 26 && PageKeys.CaptionUnder < 12);
    }

    [Fact]
    public void TheKeyColumnsFitTheWidestKeyAndLeaveTheNameTheRest()
    {
        // the plate's widths when every key is short
        Assert.Equal((146f, 135f), KeysModel.Columns(40, 0, 900));
        // a three-key chord's cap: the keyboard column grows to it, nothing is cut
        var (k, p) = KeysModel.Columns(190, 0, 900);
        Assert.Equal(214f, k);
        Assert.Equal(135f, p);
        // never more than half the row: the action's name keeps the other half, both columns at least the plate's
        (k, p) = KeysModel.Columns(600, 500, 900);
        Assert.True(k + p <= 450.5f);
        Assert.True(k >= 146 && p >= 135);
        // a narrow book still has the plate's two columns
        Assert.Equal((146f, 135f), KeysModel.Columns(600, 500, 300));
    }

    [Fact]
    public void ALongNameIsCutWithAnEllipsis()
    {
        static float W(string s) => s.Length * 11;
        var name = "Open the expedition planner's waypoint and supply overview for this world";
        var cut = TextFit.Ellipsize(name, 380, W);
        Assert.EndsWith("…", cut);
        Assert.True(W(cut) <= 380);
        Assert.StartsWith("Open the expedition", cut);
    }

    [Fact]
    public void APadButtonHasAGlyphAndACombinationHasWords()
    {
        Assert.Equal(UiHintAction.Search, KeysModel.Glyph(KeyChord.Parse("Pad:Y")));
        Assert.Equal(UiHintAction.Previous, KeysModel.Glyph(KeyChord.Parse("Pad:LB")));
        Assert.Null(KeysModel.Glyph(KeyChord.Parse("Pad:LB+A")));
        Assert.Null(KeysModel.Glyph(F6));
        Assert.Equal("LB + A", KeysModel.PadWords(KeyChord.Parse("Pad:LB+A")));
        Assert.Equal("D-pad up", KeysModel.PadWords(KeyChord.Parse("Pad:Up")));
    }
}

public sealed class KeyCaptureTests
{
    private static CaptureStep Take(KeyCapture c, string key, out KeyChord chord)
    {
        var k = KeyChord.Parse(key);
        return c.Take(k.VirtualKey, 0, k.Mods, out chord);
    }

    [Fact]
    public void TheKeyboardColumnTakesAKeyWithItsModifiers()
    {
        var c = new KeyCapture();
        c.Arm("x", KeyDevice.Keyboard);
        Assert.Equal(CaptureStep.Bind, Take(c, "Ctrl+K", out var chord));
        Assert.Equal("Ctrl+K", chord.ToString());
        Assert.False(c.Armed);
        // the mouse's side button and the wheel too
        c.Arm("x", KeyDevice.Keyboard);
        Assert.Equal(CaptureStep.Bind, Take(c, "Shift+Mouse4", out chord));
        Assert.Equal("Shift+Mouse4", chord.ToString());
    }

    [Fact]
    public void APunctuationKeyIsSavedByItsPlace()
    {
        var c = new KeyCapture();
        c.Arm("x", KeyDevice.Keyboard);
        // the key left of 1 on a UK layout (VK_OEM_8, scan 0x29) is Backquote
        Assert.Equal(CaptureStep.Bind, c.Take(0xDF, 0x29, KeyMods.None, out var chord));
        Assert.Equal("Backquote", chord.ToString());
    }

    [Fact]
    public void EscapeAndThePadsBCancel()
    {
        var c = new KeyCapture();
        c.Arm("x", KeyDevice.Keyboard);
        Assert.Equal(CaptureStep.Cancel, c.Take(0x1B, 1, KeyMods.None, out _));
        Assert.False(c.Armed);
        c.Arm("x", KeyDevice.Controller);
        Assert.Equal(CaptureStep.Cancel, Take(c, "Pad:B", out _));
        Assert.False(c.Armed);
        // B with LB held is a combination, not Back
        c.Arm("x", KeyDevice.Controller);
        Assert.Equal(CaptureStep.Wait, Take(c, "Pad:LB", out _));
        Assert.Equal(CaptureStep.Bind, c.Take(PadKeys.B, 0, KeyMods.PadLB, out var chord));
        Assert.Equal("Pad:LB+B", chord.ToString());
    }

    [Fact]
    public void TheOtherDevicesPressIsRefusedAndTheCaptureWaits()
    {
        var c = new KeyCapture();
        c.Arm("x", KeyDevice.Keyboard);
        Assert.Equal(CaptureStep.Refused, Take(c, "Pad:A", out _));
        Assert.True(c.Armed);
        Assert.Equal("keyspage.refused.want_keyboard", c.Refusal);
        c.Arm("x", KeyDevice.Controller);
        Assert.Equal(CaptureStep.Refused, Take(c, "K", out _));
        Assert.Equal("keyspage.refused.want_pad", c.Refusal);
        // a wheel notch scrolls the page while the Controller column listens
        Assert.Equal(CaptureStep.Pass, Take(c, "WheelDown", out _));
        Assert.True(c.Armed);
        Assert.Equal(CaptureStep.Bind, Take(c, "Pad:Y", out var chord));
        Assert.Equal("Pad:Y", chord.ToString());
    }

    [Fact]
    public void AShoulderButtonMakesACombinationOrBindsAloneOnRelease()
    {
        var c = new KeyCapture();
        c.Arm("x", KeyDevice.Controller);
        Assert.Equal(CaptureStep.Wait, Take(c, "Pad:LB", out _));
        Assert.Equal((uint)PadKeys.LB, c.Held);
        Assert.False(c.Released(PadButtons.LB, out _));  // still held
        Assert.True(c.Released(PadButtons.None, out var chord));
        Assert.Equal("Pad:LB", chord.ToString());
        Assert.False(c.Armed);
        // the newest one let go with another still held: that combination
        c.Arm("x", KeyDevice.Controller);
        Take(c, "Pad:LB", out _);
        Take(c, "Pad:RT", out _);
        Assert.False(c.Released(PadButtons.LB | PadButtons.RT, out _));
        Assert.True(c.Released(PadButtons.LB, out chord));
        Assert.Equal("Pad:LB+RT", chord.ToString());
    }

    [Fact]
    public void AShoulderButtonTheRenderThreadHasNotSeenHeldYetIsNotLetGo()
    {
        // the press comes from the game's controller poll (the window thread's capture box), the render thread's view of the
        // buttons is latched once a frame: a press that landed after this frame's latch is not in it yet. That is no release:
        // LB held for LB + A must not bind LB alone
        var now = 1000L;
        var c = new KeyCapture { Clock = () => now };
        c.Arm("x", KeyDevice.Controller);
        Assert.Equal(CaptureStep.Wait, Take(c, "Pad:LB", out _));
        now += 5;
        Assert.False(c.Released(PadButtons.None, out _));  // the view is older than the press
        Assert.True(c.Armed);
        now += 16;
        Assert.False(c.Released(PadButtons.LB, out _));  // now it shows LB held
        Assert.Equal(CaptureStep.Bind, c.Take(PadKeys.A, 0, KeyMods.PadLB, out var chord));
        Assert.Equal("Pad:LB+A", chord.ToString());
        // a tap too short for any view to see it held binds alone after a moment
        c.Arm("x", KeyDevice.Controller);
        Take(c, "Pad:RB", out _);
        Assert.False(c.Released(PadButtons.None, out _));
        now += KeyCapture.UnseenReleaseMs;
        Assert.True(c.Released(PadButtons.None, out chord));
        Assert.Equal("Pad:RB", chord.ToString());
    }

    [Fact]
    public void ARefusedPressIsRememberedForAMoment()
    {
        // the refused Enter or A also reaches ImGui, which activates the listening cell: the page must not take that as the
        // player's click that stops the capture
        var now = 5000L;
        var c = new KeyCapture { Clock = () => now };
        c.Arm("x", KeyDevice.Controller);
        Assert.False(c.RefusedJustNow);
        Assert.Equal(CaptureStep.Refused, Take(c, "Enter", out _));
        Assert.True(c.RefusedJustNow);
        now += 400;
        Assert.False(c.RefusedJustNow);
    }

    [Fact]
    public void NothingIsTakenWhenItIsNotArmed()
    {
        var c = new KeyCapture();
        Assert.Equal(CaptureStep.Pass, Take(c, "K", out _));
        Assert.False(c.Released(PadButtons.None, out _));
    }
}

/// <summary>The Keys page's capture through UiEngine's window-thread key hook, with the shell's context (no game: a fake
/// kiln.ui table).</summary>
[Collection(UiSerial.Name)]
public sealed class KeysPageCaptureTests : IDisposable
{
    private readonly IKilnBackend _previous;
    private readonly KeyBinding _binding;
    private readonly PageKeys _page = new();
    private readonly ShellNav _nav = new();
    private readonly ShellPageContext _ctx;

    public KeysPageCaptureTests()
    {
        _previous = Backend.Current;
        FakeUiTable.Install();
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        _binding = KeyBindings.Register("test.keyspage." + Guid.NewGuid().ToString("N"), "F2", null, "A test action", "Tests");
        _nav.Open(ShellSection.Keys);
        _ctx = new ShellPageContext(_nav);
        FakeUiTable.MenuOpen = true;
        KilnShell.SetForTests(open: true);
    }

    public void Dispose()
    {
        UiEngine.ArmCapture(null);
        UiEngine.EndMenuFrame();
        KilnShell.SetForTests(open: false);
        _binding.Dispose();
        Backend.Current = _previous;
        UiNative.ResetForTests();
        FakeUiTable.Free();
    }

    private static bool Press(uint vk, KeyMods mods = KeyMods.None)
    {
        var down = new UiNative.Key { Size = 24, Vk = vk, Down = 1, Mods = (uint)mods };
        var consumed = UiEngine.Key(down);
        UiEngine.Key(down with { Down = 0 });
        return consumed;
    }

    // one shell frame of the page: the context reset, the page's tick (the capture's box, the keys it holds); modal: the
    // shell's confirmation is up over the page
    private bool Frame(bool modal = false)
    {
        _ctx.BeginFrame(_nav.TakeEntry());
        _ctx.ModalUp = modal;
        _page.Tick(_ctx);
        UiEngine.EndMenuFrame();
        return _ctx.HoldsKeys;
    }

    private KeyAction Action() => _page.Action(_binding.Id) ?? throw new InvalidOperationException("no action");

    [Fact]
    public void EscapeDuringACaptureCancelsItAndTheShellStaysWhereItIs()
    {
        _page.StartCapture(Action(), KeyDevice.Keyboard);
        Assert.True(Frame());  // listening: the page holds the shell's keys
        var route = _nav.Route;
        Assert.True(Press(0x1B));  // Escape: the capture box takes it
        Assert.False(_page.Capture.Armed);
        Assert.Equal("F2", _binding.Key.ToString());
        // kiln.ui hands that Escape to ImGui too: the page still holds the keys on the frames that may see it, so the
        // shell's Back does not also run (it reads Escape only when the page did not hold the keys)
        Assert.True(Frame());
        Assert.True(Frame());
        Assert.False(Frame());
        Assert.True(_nav.IsOpen);
        Assert.Equal(ShellSection.Keys, _nav.Section);
        Assert.Equal(route, _nav.Route);
    }

    [Fact]
    public void ThePadsBDuringACaptureCancelsItToo()
    {
        _page.StartCapture(Action(), KeyDevice.Controller);
        Assert.True(Frame());
        Assert.True(Press(PadKeys.B));
        Assert.False(_page.Capture.Armed);
        Assert.Equal("F2", _binding.Key.ToString());
        Assert.True(Frame());
        Assert.Equal(ShellSection.Keys, _nav.Section);
    }

    [Fact]
    public void QDuringACaptureIsTheNewKeyNotTheShellsSectionStep()
    {
        _page.StartCapture(Action(), KeyDevice.Keyboard);
        Frame();
        KilnShell.TakeQueuedForTests();
        Assert.True(Press(0x51));  // Q
        Assert.Equal("Q", _binding.Key.ToString());
        var (steps, letters) = KilnShell.TakeQueuedForTests();
        Assert.Equal(0, steps);
        Assert.Equal(0, letters);
        Assert.False(_page.Capture.Armed);
    }

    [Fact]
    public void ACaptureLastsOnlyWhileThePageDraws()
    {
        _page.StartCapture(Action(), KeyDevice.Keyboard);
        Frame();
        UiEngine.EndMenuFrame();  // a frame without the page (another section): UiEngine drops the box
        Assert.False(Press(0x4B));  // K is not taken
        Frame();
        Assert.False(_page.Capture.Armed);
        Assert.Equal("F2", _binding.Key.ToString());
    }

    [Fact]
    public void AShellConfirmationEndsTheCapture()
    {
        // a confirmation (Ui.Confirm, the shell's modal) opens while the page listens: the next key is the confirmation's
        // (Enter answers it), never the binding's new key
        _page.StartCapture(Action(), KeyDevice.Keyboard);
        Frame();
        Frame(modal: true);
        Assert.False(_page.Capture.Armed);
        Assert.False(Press(0x0D));  // Enter is not taken
        Assert.Equal("F2", _binding.Key.ToString());
    }

    [Fact]
    public void ACaptureEndsWhenItsBindingGoes()
    {
        // the binding's mod unloads while the page listens: no key is saved for a binding nobody has (keybinds.json would
        // keep it), and no "the menu's key" warning is shown for it
        var gone = KeyBindings.Register("test.keyspage.gone." + Guid.NewGuid().ToString("N"), "F3", null, "Going", "Tests");
        _page.RefreshForTests();
        var action = _page.Action(gone.Id) ?? throw new InvalidOperationException("no action");
        _page.StartCapture(action, KeyDevice.Keyboard);
        Frame();
        gone.Dispose();
        Frame();
        Assert.False(_page.Capture.Armed);
        Assert.False(Press(0x4B));  // K is not taken
    }

    [Fact]
    public void TypingInTheSearchBoxIsNeverABindingsKeyNorTheCapturesKey()
    {
        var fired = 0;
        using var typed = KeyBindings.Register("test.keyspage.typed." + Guid.NewGuid().ToString("N"), "K", () => fired++, "Typed", "Tests");
        _page.StartCapture(Action(), KeyDevice.Keyboard);
        Frame();
        Assert.True(_page.Capture.Armed);
        // the player clicked the search box while the cell listened: what kiln.ui hands over is text now (TextInput)
        _page.SearchForTests("ti", typing: true);
        var letter = new UiNative.Key { Size = 24, Vk = 0x4B, Down = 1, TextInput = 1, Captured = 1 };
        KilnShell.TakeQueuedForTests();
        Assert.False(UiEngine.Key(letter));              // not taken: the box types it
        UiEngine.Key(letter with { Down = 0 });
        Assert.Equal("F2", _binding.Key.ToString());     // the capture bound nothing
        Assert.Equal(0, fired);                          // and no binding on that key fired
        Assert.Equal(0, typed.TakePresses());
        // more typing, with Shift and with a letter the shell takes for its own: still text
        Assert.False(UiEngine.Key(letter with { Vk = 0x51 }));
        Assert.False(UiEngine.Key(letter with { Vk = 0x4B, Mods = (uint)KeyMods.Shift }));
        Assert.Equal(0, KilnShell.TakeQueuedForTests().Steps);
        // the page ends the capture and keeps the focus in the box (no cell takes it back from what is typed)
        Frame();
        Assert.False(_page.Capture.Armed);
        Assert.False(_page.RestoresCellForTests);
        Assert.Null(UiEngine.CaptureId);
    }

    [Fact]
    public void ACaptureThatEndsAnyOtherWayGivesItsCellTheFocusBack()
    {
        _page.StartCapture(Action(), KeyDevice.Keyboard);
        Frame();
        UiEngine.EndMenuFrame();  // the box goes without the search having the keyboard (the menu closed)
        Frame();
        Assert.False(_page.Capture.Armed);
        Assert.True(_page.RestoresCellForTests);
    }

    [Fact]
    public void TheSearchLeavesTheModsWithThatNameAndAnEmptyBoxEveryOne()
    {
        _page.RefreshForTests();
        var all = _page.ShownForTests.Select(g => g.Name).ToArray();
        Assert.Contains("Tests", all);
        _page.SearchForTests("tEsT");
        var shown = _page.ShownForTests.Select(g => g.Name).ToArray();
        Assert.Contains("Tests", shown);
        Assert.DoesNotContain("Kiln", shown);
        Assert.All(shown, n => Assert.Contains("test", n, StringComparison.OrdinalIgnoreCase));
        _page.SearchForTests("no such mod");
        Assert.Empty(_page.ShownForTests);
        _page.SearchForTests("");
        Assert.Equal(all, _page.ShownForTests.Select(g => g.Name));
        // the model stays whole under a search: a shared key is still shared with a mod the term hides
        _page.SearchForTests("no such mod");
        Assert.NotNull(_page.Action(_binding.Id));
    }

    [Fact]
    public void ABindingTheSearchHidesIsShownWhenTheMenuOpensItDirectly()
    {
        _page.SearchForTests("no such mod");
        Assert.Empty(_page.ShownForTests);
        Assert.True(_page.Open("binding:" + _binding.Id, _ctx));  // "show me this action" (a mod's menu entry, a toast)
        Assert.Contains(_page.ShownForTests, g => g.Actions.Any(a => a.Id == _binding.Id));
    }

    [Fact]
    public void BackCancelsACaptureAndThenLeavesItToTheShell()
    {
        _page.StartCapture(Action(), KeyDevice.Keyboard);
        Frame();
        Assert.False(UiWidgets.Available);  // no kiln.ui.widgets here: the page's Back is today's page's
        Assert.False(_page.Back(_ctx));
    }
}

public sealed class KeybindsFileTests
{
    [Fact]
    public void KeybindsJsonIsReplacedWholeNeverLeftHalfWritten()
    {
        // a game that crashes while keybinds.json is written must not lose every binding (Load falls back to the defaults
        // on a file it cannot read): the new text goes to a file beside it, which then replaces it in one step
        var dir = Directory.CreateTempSubdirectory("kiln-keybinds-");
        try
        {
            var path = Path.Combine(dir.FullName, "keybinds.json");
            File.WriteAllText(path, "{\"bindings\":{\"a\":\"F1\"}}");
            KeyBindings.WriteAtomic(path, "{\"bindings\":{\"a\":\"F2\"}}");
            Assert.Equal("{\"bindings\":{\"a\":\"F2\"}}", File.ReadAllText(path));
            Assert.Equal(["keybinds.json"], dir.GetFiles().Select(f => f.Name));
        }
        finally
        {
            dir.Delete(true);
        }
    }
}

public sealed class ServerModelTests
{
    private static string? NoName(string id) => id == "flame-altars" ? "Flame Altars" : null;

    [Fact]
    public void AHostedWorldListsItsPlayersHostFirstThenAsTheyJoined()
    {
        var v = ServerModel.Build(new ServerFacts
        {
            NetworkOn = true, ServerRole = true, ClientRole = true, ServerName = "Embervale", Content = ContentSyncState.Hosting,
            Peers =
            [
                new ServerPeerFact("Wren", NetPeerState.Ready, false, TimeSpan.FromMilliseconds(24.4), null, 3),
                new ServerPeerFact("Aster", NetPeerState.Ready, true, null, null, 3),
                new ServerPeerFact("Gone", NetPeerState.Closed, false, null, null, 0),
                new ServerPeerFact("Bram", NetPeerState.Vanilla, false, TimeSpan.FromMilliseconds(40), null, 0),
            ],
        }, NoName);
        Assert.Equal(ServerKind.Hosting, v.Kind);
        Assert.Equal("Embervale", v.Title);
        Assert.True(v.PlayersKnown);
        Assert.Equal(["Aster", "Wren", "Bram"], v.Players.Select(p => p.Name));
        Assert.True(v.Players[0].Self);
        Assert.Equal("24 ms", v.Players[1].Latency);
        Assert.Equal("No Kiln", v.Players[2].Role);
        Assert.Equal("3", v.Stats[0].Value);
        Assert.Equal(UiTone.Ok, v.StateTone);
        Assert.Empty(v.Sync);
    }

    [Fact]
    public void AJoinedServerShowsItsKilnRoundTripSyncAndModsByName()
    {
        var v = ServerModel.Build(new ServerFacts
        {
            NetworkOn = true, ClientRole = true, Link = NetPeerState.Ready, ServerName = " Embervale ", ServerKiln = "0.2.0-dev.32.2+20261130.abc",
            RoundTrip = TimeSpan.FromMilliseconds(31), ServerMods = [("flame-altars", "1.2.0"), ("big_stacks", "0.3")],
            Content = ContentSyncState.Applied, ContentApplied = 12, ConfigsReceived = 3, ConfigsUsed = 2,
            Warnings = ["the server has a mod you lack"],
        }, NoName);
        Assert.Equal(ServerKind.Joined, v.Kind);
        Assert.Equal("Embervale", v.Title);
        Assert.Equal("Kiln 0.2.0-dev.32.2", v.Sub);
        Assert.Equal("0.2.0-dev.32.2", v.Stats[0].Value);
        Assert.Equal("31 ms", v.Stats[1].Value);
        Assert.Equal(("Big stacks", "0.3"), v.Mods[0]);
        Assert.Equal(("Flame Altars", "1.2.0"), v.Mods[1]);
        Assert.False(v.PlayersKnown);
        Assert.Single(v.Warnings);
        Assert.Contains(v.Sync, s => s.Tone == UiTone.Ok && s.Value.Contains("12", StringComparison.Ordinal));
    }

    [Theory]
    [InlineData(NetPeerState.Vanilla, UiTone.Warn)]
    [InlineData(NetPeerState.Rejected, UiTone.Bad)]
    [InlineData(NetPeerState.Connecting, UiTone.Neutral)]
    public void TheHandshakesStateHasItsTone(NetPeerState link, UiTone tone) =>
        Assert.Equal(tone, ServerModel.Build(new ServerFacts { NetworkOn = true, Link = link }, NoName).StateTone);

    [Theory]
    // escape, pad B, a field has the keyboard now, it had it last frame, a widget of the dialog had the press, the shell's
    // confirmation is up, a link's question is open -> the dialog closes
    [InlineData(true, false, false, false, false, false, false, true)]
    [InlineData(false, true, false, false, false, false, false, true)]
    [InlineData(false, false, false, false, false, false, false, false)]
    [InlineData(true, false, true, false, false, false, false, false)]   // Escape leaves the field first
    [InlineData(true, false, false, true, false, false, false, false)]   // the Escape that left it
    [InlineData(false, true, false, false, true, false, false, false)]   // B closed the dialog's drop-down
    [InlineData(true, false, false, false, false, true, false, false)]   // the confirmation takes it
    [InlineData(true, false, false, false, false, false, true, false)]   // the link's question takes it
    public void TheServerDialogClosesOnItsOwnBack(bool escape, bool padB, bool typing, bool typedBefore, bool widgetHeld, bool modalUp,
        bool linkAsked, bool closes) =>
        Assert.Equal(closes, ServerDialogKeys.Closes(escape, padB, typing, typedBefore, widgetHeld, modalUp, linkAsked));

    [Fact]
    public void TheServerDialogsButtonsGoInItsFootOnlyWhenTheyFit()
    {
        // style.css .dialog .actions: one line, right-aligned, 12 units apart; a server's window may send up to 200 buttons
        // with 64-character labels: what does not fit on the foot's line stays in the rows
        Assert.True(ServerDialogLook.FootFits([170, 190], 12, 555));
        Assert.True(ServerDialogLook.FootFits([170, 190, 170], 12, 555));  // 554: three short ones still fit
        Assert.False(ServerDialogLook.FootFits([170, 190, 200], 12, 555));
        Assert.False(ServerDialogLook.FootFits([600], 12, 555));
        Assert.False(ServerDialogLook.FootFits([], 12, 555));
    }

    [Fact]
    public void WithoutAServerThePageSaysSo()
    {
        var v = ServerModel.Build(new ServerFacts(), NoName);
        Assert.Equal(ServerKind.None, v.Kind);
        Assert.Empty(v.Players);
        Assert.Empty(v.Mods);
        Assert.NotNull(v.Sub);
    }
}

public sealed class ConflictsModelTests
{
    private const string Report = """
    {
      "format": 1,
      "fields": [
        { "registry": "items", "id": "game:wood_logs", "field": "maxStack", "displayName": "Wood Logs", "result": 500,
          "winner": "stack-plus",
          "writers": [ { "mod": "big-stacks", "who": "big-stacks", "value": 200 }, { "mod": "stack-plus", "who": "stack-plus", "value": 500 } ] },
        { "registry": "balance", "id": "game:balance", "field": "altarsPerFlameLevel", "displayName": "Balance", "result": [1, 2],
          "winner": "more-flame-altars/altars",
          "writers": [ { "mod": "more-flame-altars", "who": "more-flame-altars/altars", "value": [1, 2] } ] },
        { "registry": "lootTables", "id": "game:chest_a", "field": "entries[3].chance", "result": 0.25, "winner": null,
          "writers": [ { "mod": "a", "value": 0.5 }, { "who": "shroudforge:Loot_Tweaks", "value": 0.75 } ] },
        { "registry": "items", "id": "game:x", "field": "raw", "raw": true, "writers": [ { "mod": "a" }, { "mod": "b" } ] }
      ],
      "conflicts": [ { "field": "items[game:wood_logs].maxStack", "text": "stack-plus over big-stacks at 0x7ff6aabbccdd" } ],
      "instance": [
        { "registry": "creatureState", "field": "health", "writers": [ { "who": "regen" }, { "who": "god-mode" } ] },
        { "registry": "frame", "field": "transform.position.x", "writers": [ { "who": "dressed-to-kill" } ] }
      ]
    }
    """;

    private static string? Names(string id) => id switch { "big-stacks" => "Big Stacks", "stack-plus" => "Stack Plus", _ => null };

    [Fact]
    public void OnlyRecordsTwoOwnersChangeAreListedDefinitionsFirst()
    {
        var r = ConflictsModel.Read(Report, Names)!;
        Assert.Equal(3, r.Count);
        Assert.False(r[0].Live);
        Assert.False(r[1].Live);
        Assert.True(r[2].Live);
    }

    [Fact]
    public void ARecordHasNamesItsAppliedOrderAndTheEffectiveValue()
    {
        var rec = ConflictsModel.Read(Report, Names)![0];
        Assert.Equal("Items", rec.Area);
        Assert.Equal("Wood Logs · Max stack", rec.Title);
        Assert.Equal(["Big Stacks", "Stack Plus"], rec.Changes.Select(c => c.Who));
        Assert.Equal(["200", "500"], rec.Changes.Select(c => c.Value));
        Assert.Equal("Stack Plus", rec.Winner?.Who);
        Assert.Equal("500", rec.Result);
        Assert.Contains("Stack Plus", rec.Why, StringComparison.Ordinal);
        // the raw view only: the place and the registry's sentence, with the address hidden
        Assert.Equal("items[game:wood_logs].maxStack", rec.Raw);
        Assert.DoesNotContain("0x7ff6", rec.Detail, StringComparison.Ordinal);
        Assert.DoesNotContain("maxStack", rec.Title, StringComparison.Ordinal);
    }

    [Fact]
    public void AnUnnamedEntryAPackageAndAListElementReadAsWords()
    {
        var rec = ConflictsModel.Read(Report, Names)![1];
        Assert.Equal("Loot tables", rec.Area);
        Assert.Equal("Chest a · Entries 4 · chance", rec.Title);
        Assert.Equal("A", rec.Changes[0].Who);
        Assert.Equal("Loot tweaks (ShroudForge)", rec.Changes[1].Who);
        Assert.Null(rec.Winner);  // the game's own value is in effect
        Assert.Equal("0.25", rec.Result);
    }

    [Fact]
    public void ALiveValueListsItsHolders()
    {
        var rec = ConflictsModel.Read(Report, Names)![2];
        Assert.Equal(["Regen", "God mode"], rec.Changes.Select(c => c.Who));
        Assert.All(rec.Changes, c => Assert.Equal("", c.Value));
        Assert.Equal("Health", rec.Title);
    }

    // HadToRegister's report (32.3): the hosted ShroudForge journal hit its time limit, so its unnamed bucket sits on every field
    // of the entry as an archive row (the value from before Kiln), under one mod's old patch. The native registry and the
    // launcher count no conflict: the page neither. The lines are as compose.cpp writes them: a registry edit over an archive row
    // or a stand-in gets a line of its own (D1), which is no second mod either
    private const string ArchiveReport = """
    {
      "format": 1,
      "fields": [
        { "registry": "balance", "id": "game:balance", "field": "altarsPerFlameLevel", "displayName": "Balance", "result": [1, 2],
          "winner": "more-flame-altars/altars", "base": { "origin": "archive", "value": [1] },
          "writers": [ { "kind": "archiveWriter", "who": "shroudforge-hosted:unattributed", "named": "entry", "value": [1] },
                       { "kind": "oldPatch", "mod": "more-flame-altars", "who": "more-flame-altars/altars", "value": [1, 2] } ] },
        { "registry": "items", "id": "game:wood_logs", "field": "maxStack", "displayName": "Wood Logs", "result": 500,
          "winner": "stack-plus",
          "writers": [ { "kind": "archiveWriter", "who": "shroudforge-hosted:unattributed", "named": "entry", "value": 100 },
                       { "kind": "registry", "mod": "big-stacks", "value": 200 },
                       { "kind": "registry", "mod": "stack-plus", "value": 500 } ] },
        { "registry": "items", "id": "game:stone", "field": "maxStack", "displayName": "Stone", "result": 300, "winner": "stack-plus",
          "writers": [ { "kind": "archiveWriter", "who": "kiln-eml:unattributed", "named": "entry", "value": 100 },
                       { "kind": "registry", "mod": "stack-plus", "value": 300 } ] },
        { "registry": "items", "id": "game:sand", "field": "maxStack", "displayName": "Sand", "result": 250, "winner": "stack-plus",
          "writers": [ { "kind": "registry", "mod": "replay.sf.big_sand-1a2b3c4d", "standIn": true, "value": 150 },
                       { "kind": "registry", "mod": "stack-plus", "value": 250 } ] },
        { "registry": "items", "id": "game:clay", "field": "maxStack", "displayName": "Clay", "result": 80, "winner": "more-flame-altars/clay",
          "writers": [ { "kind": "oldPatch", "mod": "more-flame-altars", "who": "more-flame-altars/clay", "value": 80 } ] },
        { "registry": "items", "id": "game:glass", "field": "maxStack", "displayName": "Glass", "result": 40, "winner": "stack-plus",
          "writers": [ { "kind": "archiveWriter", "who": "kiln-eml:unattributed", "named": "entry", "value": 20 },
                       { "kind": "registry", "mod": "stack-plus", "exclusive": true, "value": 40 } ] }
      ],
      "conflicts": [
        { "field": "items[game:wood_logs].maxStack", "kind": "overridden", "winner": "big-stacks", "loser": "shroudforge-hosted:unattributed",
          "certainty": "named", "text": "items[game:wood_logs].maxStack: a startup write of no package Kiln can name (hosted ShroudForge) wrote this entry in the game's archive before Kiln; big-stacks's edit wins (D1): 100 -> 200" },
        { "field": "items[game:wood_logs].maxStack", "kind": "overridden", "winner": "stack-plus", "loser": "big-stacks", "certainty": "certain",
          "text": "items[game:wood_logs].maxStack: stack-plus sets 500 over big-stacks's 200 (the later one wins)" },
        { "field": "items[game:stone].maxStack", "kind": "overridden", "winner": "stack-plus", "loser": "kiln-eml:unattributed", "certainty": "named",
          "text": "items[game:stone].maxStack: a startup write of no package Kiln can name (kiln-eml) wrote this entry in the game's archive before Kiln; stack-plus's edit wins (D1): 100 -> 300" },
        { "field": "items[game:sand].maxStack", "kind": "overridden", "winner": "stack-plus", "loser": "replay.sf.big_sand-1a2b3c4d", "certainty": "certain",
          "text": "items[game:sand].maxStack: stack-plus sets 250 over replay.sf.big_sand-1a2b3c4d's 150 (the later one wins)" },
        { "field": "items[game:clay].maxStack", "kind": "yielded", "winner": null, "loser": "replay.sf.clay_tweaks", "certainty": "certain",
          "text": "yielded: items[game:clay].maxStack was set by an earlier writer; replay.sf.clay_tweaks's edit is not applied there" },
        { "field": "items[game:glass].maxStack", "kind": "exclusive", "winner": "stack-plus", "loser": "big-stacks", "certainty": "certain",
          "text": "Conflict (exclusive): stack-plus wrote items[game:glass].maxStack exclusively; the later edit is refused" }
      ],
      "replay": [
        { "who": "shroudforge:Big_Sand", "mod": "replay.sf.big_sand-1a2b3c4d", "state": "replayed", "optIn": true, "fields": 1, "text": "replayed" },
        { "who": "shroudforge:clay_tweaks", "mod": "replay.sf.clay_tweaks", "state": "replayed", "optIn": true, "fields": 1, "text": "replayed" }
      ]
    }
    """;

    private static string? MoreNames(string id) => id == "more-flame-altars" ? "More Flame Altars" : Names(id);

    [Fact]
    public void TheValueFromBeforeKilnIsNoSecondMod()
    {
        var r = ConflictsModel.Read(ArchiveReport, MoreNames)!;
        Assert.DoesNotContain(r, x => x.Raw == "balance[game:balance].altarsPerFlameLevel");
        Assert.All(r, x => Assert.DoesNotContain("Unattributed", x.ModsLine, StringComparison.Ordinal));
        // HTR's row alone: no record, and the rail's number is 0
        var htr = ConflictsModel.Read("""
            { "format": 1, "fields": [ { "registry": "balance", "id": "game:balance", "field": "altarsPerFlameLevel", "displayName": "Balance",
              "result": [1, 2], "winner": "more-flame-altars/altars",
              "writers": [ { "kind": "archiveWriter", "who": "shroudforge-hosted:unattributed", "named": "entry", "value": [1] },
                           { "kind": "oldPatch", "mod": "more-flame-altars", "who": "more-flame-altars/altars", "value": [1, 2] } ] } ],
              "conflicts": [] }
            """, MoreNames)!;
        Assert.Empty(htr);
        var page = new PageConflicts();
        page.SetForTests(htr);
        Assert.Equal(0, page.Badge);
    }

    [Fact]
    public void ALineAgainstTheValueFromBeforeKilnListsNothing()
    {
        var r = ConflictsModel.Read(ArchiveReport, MoreNames)!;
        // a registry edit over an archive row (the D1 line), over a replayed package's stand-in, and a stand-in that yielded to
        // a mod's old patch: one mod each, never an overlap
        Assert.DoesNotContain(r, x => x.Raw == "items[game:stone].maxStack");
        Assert.DoesNotContain(r, x => x.Raw == "items[game:sand].maxStack");
        Assert.DoesNotContain(r, x => x.Raw == "items[game:clay].maxStack");
        Assert.Equal(["items[game:wood_logs].maxStack", "items[game:glass].maxStack"], r.Select(x => x.Raw));
        var page = new PageConflicts();
        page.SetForTests(r);
        Assert.Equal(2, page.Badge);
    }

    [Fact]
    public void ARealOverlapStillShowsWithTheValueFromBeforeKilnLabelled()
    {
        var r = ConflictsModel.Read(ArchiveReport, MoreNames)!;
        var rec = Assert.Single(r, x => x.Raw == "items[game:wood_logs].maxStack");
        Assert.Equal(3, rec.Changes.Count);
        Assert.Equal(2, rec.ModChanges);
        Assert.Equal(["Big Stacks", "Stack Plus"], rec.Mods);
        Assert.Equal("Stack Plus  ·  Big Stacks", rec.ModsLine);
        Assert.Equal("Stack Plus", rec.Winner?.Who);
        var before = rec.Changes[0];
        Assert.True(before.BeforeKiln);
        Assert.False(before.Effective);
        Assert.Equal("A ShroudForge mod's start-up pass (Kiln could not tell which one)", before.Who);
        Assert.Equal("100", before.Value);
        Assert.All(rec.Changes.Skip(1), c => Assert.False(c.BeforeKiln));
        Assert.Equal("Value from before Kiln", KilnText.T("conflictspage.before_kiln"));
        Assert.Contains(r, x => x.Title == "Wood Logs · Max stack");
        // the raw view's sentence is the line between the two mods, not the one about the value from before Kiln
        Assert.Contains("stack-plus sets 500 over big-stacks", rec.Detail, StringComparison.Ordinal);
    }

    [Fact]
    public void ANativeConflictLineListsTheRecordEvenWithOneMod()
    {
        // an exclusive edit refused the later one: only one mod's change applied, and the registry's line says two met
        var rec = Assert.Single(ConflictsModel.Read(ArchiveReport, MoreNames)!, x => x.Raw == "items[game:glass].maxStack");
        Assert.Equal(["Stack Plus"], rec.Mods);
        Assert.Equal(1, rec.ModChanges);
        Assert.Equal("An EML mod's start-up pass (Kiln could not tell which one)", rec.Changes[0].Who);
        Assert.True(rec.Changes[0].BeforeKiln);
        Assert.StartsWith("Conflict (exclusive)", rec.Detail, StringComparison.Ordinal);
    }

    [Fact]
    public void AStandInIsNamedByItsPackage()
    {
        // a stand-in in a listed record: the package it stands in for (replay[]'s who), never the replay id or its hash
        var r = ConflictsModel.Read("""
            { "format": 1, "fields": [ { "registry": "items", "id": "game:sand", "field": "maxStack", "displayName": "Sand", "result": 300,
              "winner": "stack-plus",
              "writers": [ { "kind": "registry", "mod": "replay.sf.big_sand-1a2b3c4d", "standIn": true, "value": 150 },
                           { "kind": "registry", "mod": "big-stacks", "value": 250 }, { "kind": "registry", "mod": "stack-plus", "value": 300 } ] },
              { "registry": "items", "id": "game:mud", "field": "maxStack", "displayName": "Mud", "result": 300, "winner": "stack-plus",
              "writers": [ { "kind": "registry", "mod": "replay.eml.mud_pack", "standIn": true, "value": 150 },
                           { "kind": "registry", "mod": "big-stacks", "value": 250 }, { "kind": "registry", "mod": "stack-plus", "value": 300 } ] } ],
              "conflicts": [],
              "replay": [ { "who": "shroudforge:Big_Sand", "mod": "replay.sf.big_sand-1a2b3c4d", "state": "replayed", "optIn": true, "fields": 1, "text": "" } ] }
            """, MoreNames)!;
        Assert.Equal(2, r.Count);
        Assert.Equal("Big sand (ShroudForge)", r[0].Changes[0].Who);
        Assert.Equal("replay.sf.big_sand-1a2b3c4d", r[0].Changes[0].WhoId);
        Assert.True(r[0].Changes[0].BeforeKiln);
        Assert.Equal("Mud pack (EML)", r[1].Changes[0].Who);  // no replay[] row: the id's own form
        Assert.Equal("Stack Plus  ·  Big Stacks", r[0].ModsLine);
    }

    [Fact]
    public void AnUnnamedStartUpPassReadsAsASentence()
    {
        Assert.Equal("A ShroudForge mod's start-up pass (Kiln could not tell which one)", ConflictsModel.Name("shroudforge-hosted:unattributed", Names));
        Assert.Equal("An EML mod's start-up pass (Kiln could not tell which one)", ConflictsModel.Name("kiln-eml:unattributed", Names));
        Assert.Equal("A start-up pass of a mod for EMF (Kiln could not tell which one)", ConflictsModel.Name("emf:unattributed", Names));
        Assert.Equal("Loot tweaks (ShroudForge)", ConflictsModel.Name("shroudforge-hosted:Loot_Tweaks", Names));
        Assert.DoesNotContain("nattributed", ConflictsModel.Name("kiln-other-hosted:unattributed", Names), StringComparison.Ordinal);
    }

    // dev.32 R2d (report.cpp): a raw map key's own chain is a field row with "rawMap": true and the key as its field; a named
    // field one writer named by a key carries the key on that writer and on its conflict line ("rawMap": "configs.0x...")
    private const string RawMapReport = """
    {
      "format": 1,
      "fields": [
        { "registry": "buffs", "id": "game:buff_burn", "field": "configs.0x765574f2", "rawMap": true, "displayName": "Burning",
          "applies": "now", "result": 3, "winner": "stack-plus",
          "writers": [ { "kind": "registry", "mod": "big-stacks", "value": 2 }, { "kind": "registry", "mod": "stack-plus", "value": 3 } ] },
        { "registry": "buffs", "id": "game:buff_frost", "field": "configs.0x33333333", "rawMap": true, "result": "0xfe2ff8bc",
          "writers": [ { "kind": "registry", "mod": "big-stacks", "value": 1 }, { "kind": "registry", "mod": "stack-plus", "value": "0xfe2ff8bc" } ] },
        { "registry": "buffs", "id": "game:buff_burn", "field": "magnitude", "displayName": "Burning", "result": 5, "winner": "stack-plus",
          "writers": [ { "kind": "registry", "mod": "big-stacks", "value": 4 },
                       { "kind": "registry", "mod": "stack-plus", "rawMap": "configs.0xfe2ff8bc", "value": 5 } ] }
      ],
      "conflicts": [
        { "field": "buffs[game:buff_burn].configs.0x765574f2", "kind": "overridden", "winner": "stack-plus", "loser": "big-stacks",
          "certainty": "certain", "text": "buffs[game:buff_burn].configs.0x765574f2: stack-plus sets 3 over big-stacks's 2 (the later one wins)" },
        { "field": "buffs[game:buff_burn].magnitude", "kind": "overridden", "winner": "stack-plus", "loser": "big-stacks", "certainty": "certain",
          "rawMap": "configs.0xfe2ff8bc", "text": "buffs[game:buff_burn].magnitude and configs.0xfe2ff8bc are one place: stack-plus wins" }
      ]
    }
    """;

    private static readonly System.Text.RegularExpressions.Regex HexKey = new(@"0x[\da-fA-F]{6,}");

    [Fact]
    public void ARawMapKeyReadsInWordsAndItsKeyOnlyInTheRawView()
    {
        var r = ConflictsModel.Read(RawMapReport, Names)!;
        Assert.Equal(3, r.Count);
        // the entry's name and the key in words; the record's place keeps the key for the raw-ID view
        Assert.Equal("Burning · Unnamed entry of Configs", r[0].Title);
        Assert.Equal("buffs[game:buff_burn].configs.0x765574f2", r[0].Raw);
        Assert.Contains("0x765574f2", r[0].Detail, StringComparison.Ordinal);
        Assert.Equal("Buff frost · Unnamed entry of Configs", r[1].Title);  // no display name: the id in words
        Assert.Equal("Buffs", r[1].Area);
        Assert.Equal("Burning · Magnitude", r[2].Title);
        // nothing the page shows outside the raw view names a key: the card, the history, the value, the reason
        foreach (var rec in r)
        {
            string[] shown = [rec.Area, rec.Title, rec.ModsLine, rec.Result, rec.Why, .. rec.Changes.SelectMany(c => new[] { c.Who, c.Value })];
            Assert.All(shown, s => Assert.DoesNotMatch(HexKey, s));
        }
    }

    [Fact]
    public void AKeyReadsInWordsWhereverItIsAField()
    {
        Assert.Equal("Unnamed entry of Configs", ConflictsModel.FieldWords("configs.0x765574F2"));
        Assert.Equal("Unnamed entry of Stats · configs", ConflictsModel.FieldWords("stats.configs.0x765574f2"));
        Assert.Equal("Altars per flame level", ConflictsModel.FieldWords("altarsPerFlameLevel"));
        // a live row with a key (no "rawMap" there): in words too
        var live = ConflictsModel.Read("""
            { "format": 1, "fields": [], "instance": [ { "registry": "buffs", "field": "configs.0x765574f2", "writers": [ { "who": "regen" }, { "who": "god-mode" } ] } ] }
            """, Names)!;
        Assert.Equal("Unnamed entry of Configs", Assert.Single(live).Title);
    }

    [Fact]
    public void NotAReportIsNull() => Assert.Null(ConflictsModel.Read("not json", Names));

    [Fact]
    public void ValuesReadAsWords()
    {
        static string V(string json) => ConflictsModel.Value(System.Text.Json.JsonDocument.Parse(json).RootElement);
        Assert.Equal("On", V("true"));
        Assert.Equal("1, 2, 3", V("[1, 2, 3]"));
        Assert.Contains("21", V("[32, 33, 35, 37, 39, 41, 42, 43, 44, 45, 46, 47, 47, 47, 47, 47, 47, 47, 47, 47, 47]"), StringComparison.Ordinal);
        Assert.Equal("2 fields", V("""{"a": 1, "b": 2}"""));
        // a reference's value names an entry: its name in words, never the Kiln id (that is the raw view's); a hex value is hidden
        Assert.Equal("Workbench", V("\"game:workbench\""));
        Assert.Equal("Wood logs, Stone", V("""["game:wood_logs", "big-stacks:stone"]"""));
        Assert.Equal("BuffStackType_Add", V("\"BuffStackType_Add\""));
        Assert.Equal("12:30", V("\"12:30\""));
        Assert.Equal("Note: kept", V("\"Note: kept\""));
        Assert.DoesNotContain("fe2ff8bc", V("\"0xfe2ff8bc\""), StringComparison.Ordinal);
    }
}

public sealed class ToolsModelTests
{
    private static string? Names(string id) => id == "more-flame-altars" ? "More Flame Altars" : null;

    [Fact]
    public void ALogLineHasItsTimeLevelSourceAndWords()
    {
        var r = KilnLogLines.Parse("[W 13:55:10.197] [kiln] config: preview names a capability", Names)!.Value;
        Assert.Equal("13:55:10", r.Time);
        Assert.Equal(LogRowLevel.Warning, r.Level);
        Assert.Equal("Kiln", r.Source);
        Assert.Equal("config: preview names a capability", r.Text);
        Assert.Equal("Emf plugin", KilnLogLines.Parse("[I 13:55:14.648] [plugin:kiln-emf.dll] EMF net: on", Names)!.Value.Source);
        Assert.Equal("More Flame Altars", KilnLogLines.Parse("[E 01:00:00.000] [more-flame-altars] failed", Names)!.Value.Source);
        Assert.Equal(LogRowLevel.Error, KilnLogLines.Parse("[E 01:00:00.000] [x] failed", Names)!.Value.Level);
        Assert.Null(KilnLogLines.Parse("   ", Names));
    }

    [Fact]
    public void TheTailKeepsWholeLinesAndItsLastRows()
    {
        var t = new KilnLogTail();
        t.Append("[I 10:00:00.000] [kiln] one\n[I 10:00:01.000] [kiln] tw", Names);
        Assert.Single(t.Rows);
        t.Append("o\n", Names);
        Assert.Equal(["one", "two"], t.Rows.Select(r => r.Text));
        for (var i = 0; i < KilnLogTail.MaxRows + 10; i++) t.Append($"[I 10:00:02.000] [kiln] line {i}\n", Names);
        Assert.Equal(KilnLogTail.MaxRows, t.Rows.Length);
        Assert.Equal($"line {KilnLogTail.MaxRows + 9}", t.Rows[^1].Text);
    }

    [Fact]
    public void ATailFarBehindJumpsToTheFilesEndInsteadOfReadingItAll()
    {
        // the Log tab comes back after a long time (or a mod floods the log): never megabytes of reads in 1 MiB steps, the
        // rows are the file's last lines at once
        var dir = Directory.CreateTempSubdirectory("kiln-tail-");
        try
        {
            var path = Path.Combine(dir.FullName, "kiln.log");
            File.WriteAllText(path, "[I 10:00:00.000] [kiln] first\n");
            var t = new KilnLogTail();
            t.Pass(path, Names);
            Assert.Equal("first", Assert.Single(t.Rows).Text);
            using (var w = new StreamWriter(path, append: true))
            {
                var pad = new string('x', 200);
                for (var i = 0; i < 20000; i++) w.Write($"[I 10:00:01.000] [kiln] line {i} {pad}\n");  // about 4.5 MB
                w.Write("[W 10:00:02.000] [kiln] the newest\n");
            }
            t.Pass(path, Names);
            Assert.Equal("the newest", t.Rows[^1].Text);
            Assert.True(t.Rows.Length > 1);
            Assert.DoesNotContain(t.Rows, r => r.Text == "first");
        }
        finally
        {
            dir.Delete(true);
        }
    }

    [Fact]
    public void ALineCutAtTheTailsStartIsSkipped()
    {
        var dir = Directory.CreateTempSubdirectory("kiln-tail-");
        try
        {
            var path = Path.Combine(dir.FullName, "kiln.log");
            using (var w = new StreamWriter(path))
                for (var i = 0; i < 3000; i++) w.Write($"[I 10:00:00.000] [kiln] row {i:D5} ................................\n");
            var t = new KilnLogTail();
            t.Pass(path, Names);
            Assert.All(t.Rows, r => Assert.StartsWith("row ", r.Text, StringComparison.Ordinal));
            Assert.Equal("row 02999 ................................", t.Rows[^1].Text);
        }
        finally
        {
            dir.Delete(true);
        }
    }

    [Fact]
    public void TheHooksReportCountsByOwner()
    {
        const string json = """
        { "targets": [ { "links": [ { "owner": "kiln" }, { "owner": "service:kiln-markers.dll" } ] }, { "links": [ { "owner": "kiln" } ] } ],
          "foreign": [ {} ], "overlaps": [], "codePatches": { "total": 165 } }
        """;
        var h = HooksSummary.Read(json, Names)!;
        Assert.Equal(2, h.Targets);
        Assert.Equal(3, h.Links);
        Assert.Equal(165, h.Patches);
        Assert.Equal(1, h.Foreign);
        Assert.Equal(("Kiln", 2), h.Owners[0]);
        Assert.Equal(("Markers service", 1), h.Owners[1]);
        Assert.Null(HooksSummary.Read("[", Names));
    }
}
