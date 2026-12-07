// SPDX-License-Identifier: MIT
// The mod UI kit (UiKit.cs, 0.2.0-dev.32.9): its layout is Kiln's pages' (the split, the book's parts), the shell's
// navigation rule (NavCue), the focus fill's inks, the sounds of hand-drawn areas (once per arrival, none for Kiln's own pages,
// which play theirs), the boxed tile's grounds, the empty state's place, and the images Kiln shares with mods (a mod's icon,
// the game's art): Kiln's own, so a mod's Dispose frees nothing; a picture of the mod's in the inspector's motif, the badge's
// width, an item slot's states and its corner's count. Over fake kiln.ui and kiln.ui.theme tables; no game, no ImGui.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033

namespace Kiln.UiKitTests;

public sealed class UiKitLayoutTests
{
    [Fact]
    public void TheSplitIsKilnsSystemPagesSplit()
    {
        // the shell's work area at 1920x1080 (plates 03-06): the book 356..1277, the inspector 1299..1848
        var k = new UiKit();
        var (book, info) = k.Split(new UiRect(356, 154, 1492, 804));
        Assert.Equal(new UiRect(356, 154, 921, 804), book);
        Assert.Equal(new UiRect(1299, 154, 549, 804), info);
        foreach (var s in new[] { 1f, 1.5f, 2f })
        {
            k.Scale = s;
            var area = new PageRect(100 * s, 50 * s, 1492 * s, 804 * s);
            var sys = SystemSplit.Of(area, s);
            var (b, i) = k.Split(new UiRect(area.X, area.Y, area.Width, area.Height));
            Assert.Equal(new UiRect(sys.Book.X, sys.Book.Y, sys.Book.Width, sys.Book.Height), b);
            Assert.Equal(new UiRect(sys.Info.X, sys.Info.Y, sys.Info.Width, sys.Info.Height), i);
        }
    }

    [Fact]
    public void TheBooksPartsAreTheCommandsPages()
    {
        // style.css .searchline (108 down, 30 in, 47 tall), .listwindow (168 down, 24 / 21 in, over the 60-unit foot)
        var k = new UiKit();
        var (search, list, foot) = k.BookLayout(new UiRect(356, 154, 921, 804));
        Assert.Equal(new UiRect(386, 262, 861, 47), search);
        Assert.Equal(new UiRect(380, 322, 876, 576), list);
        Assert.Equal(new UiRect(386, 898, 861, 60), foot);
        k.Scale = 2;
        var (s2, l2, f2) = k.BookLayout(new UiRect(0, 0, 1842, 1608));
        Assert.Equal(new UiRect(60, 216, 1722, 94), s2);
        Assert.Equal(new UiRect(48, 336, 1752, 1152), l2);
        Assert.Equal(new UiRect(60, 1488, 1722, 120), f2);
        // a book too small for its parts: no negative sizes
        var (_, tiny, _) = k.BookLayout(new UiRect(0, 0, 10, 10));
        Assert.Equal(0, tiny.Width);
        Assert.Equal(0, tiny.Height);
    }

    [Fact]
    public void SystemDrawIsTheKit()
    {
        // Kiln's system pages draw through the public kit: the same scale, the same tokens, the same text rhythm; the shell
        // plays its pages' sounds itself
        var d = new SystemDraw { S = 1.5f };
        Assert.Equal(1.5f, d.Kit.Scale);
        Assert.Same(d.T, d.Kit.Tokens);
        Assert.False(d.Kit.PlaysSounds);
        Assert.True(new UiKit().PlaysSounds);
        Assert.Equal(d.LinesIn(200, GameTextStyle.UiBody, 24, 1.36f), d.Kit.LinesIn(200, GameTextStyle.UiBody, 24, 1.36f));
        Assert.Equal(d.Line(GameTextStyle.UiCaption, 16), d.Kit.LineHeight(GameTextStyle.UiCaption, 16));
        Assert.Equal(16 * 1.2f * 1.5f, d.Kit.LineHeight(GameTextStyle.UiCaption, 16), 3);
        Assert.Equal(SystemDraw.InfoFoot, UiKit.InspectorFootUnits);
        Assert.Equal(SystemDraw.InfoSectionGap, UiKit.SectionGapUnits);
        Assert.True(UiKit.InspectorFootUnits > UiGameLook.Tokens.Metric(UiMetric.PanelPadding));
    }

    [Theory]
    [InlineData(false, false, false, false, false)]
    [InlineData(true, false, false, false, true)]   // nothing this frame: kept
    [InlineData(false, true, false, false, true)]   // a controller button shows it
    [InlineData(false, false, true, false, true)]   // a navigation key shows it
    [InlineData(true, false, false, true, false)]   // the mouse hides it
    [InlineData(false, true, false, true, true)]    // a button and the mouse in one frame: shown
    [InlineData(false, false, true, true, true)]
    public void NavigationShowsAsInKilnsMenu(bool was, bool pad, bool keys, bool mouse, bool next) =>
        Assert.Equal(next, NavCue.Next(was, pad, keys, mouse));

    [Fact]
    public void AControllerShowsNavigationByTheShellsFacts()
    {
        // the facts KilnShell reads (its B press too): a held button, or the right stick past half way (a list scrolled by it)
        static UiWidgetInput Live(PadButtons held, System.Numerics.Vector2 stick) =>
            new(UiInputDevice.Gamepad, UiGlyphFamily.Xbox, UiGlyphFamily.Auto, true, true, false, false, 0, 0, stick, held, 7, 3);
        Assert.Equal(0u, NavCue.PadHeld(Live(PadButtons.None, default)));
        Assert.Equal((uint)PadButtons.A, NavCue.PadHeld(Live(PadButtons.A, default)));
        Assert.Equal(1u << 31, NavCue.PadHeld(Live(PadButtons.None, new(0, 0.8f))));
        Assert.Equal(0u, NavCue.PadHeld(Live(PadButtons.None, new(0.3f, 0))));
        // the device changing to the controller this frame is no press of its own (the shell does not count it either)
        Assert.Equal(0u, NavCue.PadHeld(Live(PadButtons.None, default) with { DeviceFrame = 7 }));
    }

    [Fact]
    public void TextOverARowTakesTheFocusInksOnlyWhileTheFillShows()
    {
        var k = new UiKit();
        var focused = new UiWidgetState(UiWidgetResult.Focused, 0, 0, 10, 10, 1);
        var plain = new UiWidgetState(UiWidgetResult.Hovered, 0, 0, 10, 10, 1);
        k.NavVisible = false;
        Assert.False(k.FillShown(focused));
        Assert.Equal(UiToken.Ink, k.RowInk(focused));
        Assert.Equal(UiToken.Muted, k.RowInk(focused, UiToken.Muted));
        k.NavVisible = true;
        Assert.True(k.FillShown(focused));
        Assert.False(k.FillShown(plain));
        Assert.Equal(UiToken.FocusInk, k.RowInk(focused));
        Assert.Equal(UiToken.FocusSub, k.RowInk(focused, UiToken.Sub));
        Assert.Equal(UiToken.FocusSub, k.RowInk(focused, UiToken.CaptionGold));
        Assert.Equal(UiToken.Sub, k.RowInk(plain, UiToken.Sub));
    }

    [Fact]
    public void ACountForASlotsCornerIsShort()
    {
        var was = System.Globalization.CultureInfo.CurrentCulture;
        System.Globalization.CultureInfo.CurrentCulture = System.Globalization.CultureInfo.InvariantCulture;
        try
        {
            Assert.Equal("0", UiKit.CountText(0));
            Assert.Equal("7", UiKit.CountText(7));
            Assert.Equal("9,999", UiKit.CountText(9_999));
            Assert.Equal("10k", UiKit.CountText(10_000));
            Assert.Equal("12.4k", UiKit.CountText(12_400));
            Assert.Equal("99.9k", UiKit.CountText(99_940));
            Assert.Equal("100k", UiKit.CountText(99_960));  // past 99.95: no decimal
            Assert.Equal("386k", UiKit.CountText(386_000));
            Assert.Equal("1M", UiKit.CountText(999_999));   // never "1000k"
            Assert.Equal("3.1M", UiKit.CountText(3_100_000));
            Assert.Equal("2B", UiKit.CountText(2_000_000_000));
            Assert.Equal("1.5T", UiKit.CountText(1_500_000_000_000));
            Assert.Equal("-12.4k", UiKit.CountText(-12_400));
            foreach (var n in new long[] { 0, 9_999, 10_000, 99_999, 999_999, 12_345_678, 999_999_999_999, 999_000_000_000_000 })
                Assert.True(UiKit.CountText(n).Length <= 5, UiKit.CountText(n));
        }
        finally
        {
            System.Globalization.CultureInfo.CurrentCulture = was;
        }
    }

    [Fact]
    public void AnItemSlotsStatesAreKilnUiWidgetsSlotBits()
    {
        UiItem plain = default, hovered = plain with { Hovered = true }, held = hovered with { Active = true }, focused = plain with { Focused = true };
        Assert.Equal(0u, UiKit.SlotLookOf(false, plain, false, true));
        Assert.Equal(WidgetsNative.SlotHovered, UiKit.SlotLookOf(false, hovered, false, false));
        Assert.Equal(WidgetsNative.SlotHovered | WidgetsNative.SlotPressed, UiKit.SlotLookOf(false, held, false, false));
        Assert.Equal(0u, UiKit.SlotLookOf(false, plain with { Active = true }, false, false));  // a drag that left the slot: not pressed
        Assert.Equal(0u, UiKit.SlotLookOf(false, focused, false, false));  // the focus outline only while navigation shows
        Assert.Equal(WidgetsNative.SlotFocused, UiKit.SlotLookOf(false, focused, false, true));
        Assert.Equal(WidgetsNative.SlotSelected | WidgetsNative.SlotDisabled, UiKit.SlotLookOf(true, plain, true, true));
    }

    [Fact]
    public void TheKitNeedsItsFrame()
    {
        var k = new UiKit();
        Assert.Throws<InvalidOperationException>(() => k.Draw);
        Assert.Throws<ArgumentNullException>(() => k.Begin(null!));
        Assert.Equal(1, k.TextGrow);
        var c = k.TokenColor(UiToken.Ink, 0.5f);
        Assert.Equal((byte)MathF.Round(k.Tokens[UiToken.Ink].A * 0.5f), c.A);
    }
}

[Collection(UiSerial.Name)]
public sealed unsafe class UiKitDrawTests : IDisposable
{
    private readonly IKilnBackend _previous;
    private ThemeNative.Table* _theme;
    private static UiNative.Item _item;
    private static readonly List<uint> Sounds = [];
    private static readonly List<(float X0, float Y0, float X1, float Y1, uint Color)> Rects = [];
    private static readonly List<(string Text, float X, float Y)> Texts = [];
    private static readonly List<ulong> Freed = [];
    private static readonly List<(ulong Image, float W, float H)> Images = [];
    private static ulong _nextImage = 500;

    public UiKitDrawTests()
    {
        _previous = Backend.Current;
        FakeUiTable.Install();
        ref var t = ref FakeUiTable.Table->Base.Base.Base;
        t.ImageLoad = &ImageLoad;
        t.ImageSize = &ImageSize;
        t.ImageFree = &ImageFree;
        t.Image = &Image;
        ref var t3 = ref FakeUiTable.Table->Base;
        t3.GetItem = &GetItem;
        t3.SelectableEx = &Selectable;
        t3.DrawRectIn = &DrawRect;
        _theme = (ThemeNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(ThemeNative.Table));
        _theme->Header = new ServiceHeader { Size = (uint)sizeof(ThemeNative.Table), Version = 1 };
        _theme->GetTokens = &NoTokens;
        _theme->PushTokens = &PushTokens;
        _theme->Pop = &Pop;
        _theme->GetScale = &NoScale;
        _theme->Text = &Text;
        _theme->TextSize = &TextSize;
        _theme->GetArt = &NoArt;
        _theme->GetArtPath = &ArtPath;
        _theme->DrawNineSlice = &NineSlice;
        _theme->PlaySound = &Sound;
        FakeUiTable.Other[ThemeNative.Service] = (nint)_theme;
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        _item = default;
        Sounds.Clear();
        Rects.Clear();
        Texts.Clear();
        Freed.Clear();
        Images.Clear();
    }

    public void Dispose()
    {
        FakeUiTable.Other.Remove(ThemeNative.Service);
        Backend.Current = _previous;
        UiNative.ResetForTests();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        FakeUiTable.Free();
        NativeMemory.Free(_theme);
        _theme = null;
    }

    [Fact]
    public void AHandDrawnAreaSoundsOncePerArrival()
    {
        var k = new UiKit();
        var ui = new UiDraw();
        _item = new UiNative.Item { Hovered = 1, Visible = 1 };
        k.Begin(ui).Hit("##a", 0, 0, 100, 40);
        Assert.Equal([(uint)UiSound.Hover], Sounds);
        k.Begin(ui).Hit("##a", 0, 0, 100, 40);  // still on it: silent
        Assert.Single(Sounds);
        k.Begin(ui).Hit("##b", 0, 40, 100, 80);  // the next row
        Assert.Equal(2, Sounds.Count);
        // keyboard or controller focus lands on a row: its focus sound, only while navigation shows
        _item = new UiNative.Item { Focused = 1, Visible = 1 };
        k.NavVisible = false;
        k.Begin(ui).Hit("##c", 0, 80, 100, 120);
        Assert.Equal(2, Sounds.Count);
        FakeUiTable.Pressed.Add(UiKey.Down);  // a navigation key: navigation shows (the shell's rule)
        k.Begin(ui).Hit("##d", 0, 120, 100, 160);
        FakeUiTable.Pressed.Clear();
        Assert.True(k.NavVisible);
        Assert.Equal((uint)UiSound.Focus, Sounds[^1]);
        // Kiln's own pages (SystemDraw) play their own sounds: the kit stays silent for them
        var d = new SystemDraw { Ctx = new ShellPageContext(new ShellNav()) };
        d.Kit.BeginFor(ui, 1, true);
        _item = new UiNative.Item { Hovered = 1, Focused = 1, Visible = 1 };
        var count = Sounds.Count;
        d.Hit("##e", 0, 0, 10, 10);
        Assert.Equal(count, Sounds.Count);
    }

    [Fact]
    public void TwoBeginsInOneFrameDoNotReplayTheHoverSound()
    {
        // a page that begins its kit for each of two panels in one frame: the area hovered last frame is still known
        var k = new UiKit();
        var ui = new UiDraw();
        _item = new UiNative.Item { Hovered = 1, Visible = 1 };
        for (ulong frame = 10; frame < 14; frame++)
        {
            ui.Frame.Number = frame;
            k.Begin(ui).Hit("##a", 0, 0, 100, 40);
            k.Begin(ui);  // the second panel
        }
        Assert.Single(Sounds);
    }

    [Fact]
    public unsafe void AnInkKeepsTheTypeOfTheTokensItIsDrawnUnder()
    {
        // a window's own override (UiDraw.TokenOverride) leaves the revision as it is: its UiBody at 40 units must not reach
        // Kiln's pages through the shared ink cache, nor theirs reach it
        var t = UiGameLook.Defaults();
        var big = t;
        ((ThemeNative.TypeToken*)big.Type)[(int)GameTextStyle.UiBody - UiGameLook.FirstTypeStyle].Size = 40;
        UiTokens plain = new(t), window = new(big);
        Assert.Equal(plain.Revision, window.Revision);
        var a = UiKit.InkOf(plain, GameTextStyle.UiBody, UiToken.Sub);
        var b = UiKit.InkOf(window, GameTextStyle.UiBody, UiToken.Sub);
        Assert.NotSame(a, b);
        Assert.Same(a, UiKit.InkOf(new UiTokens(t), GameTextStyle.UiBody, UiToken.Sub));  // the same type: made once
        Assert.Same(a, SystemDraw.InkOf(plain, GameTextStyle.UiBody, UiToken.Sub));
    }

    [Fact]
    public void TheTileShowsTheCreamFillOnlyWithNavigation()
    {
        var k = new UiKit();
        var ui = new UiDraw();
        var t = k.Begin(ui).Tokens;
        var focused = new UiItem(0, 0, 100, 40, false, false, true, false, true, false, false, false);
        k.NavVisible = false;
        Assert.False(k.Tile(0, 0, 100, 40, false, focused));
        Assert.Equal(t[UiToken.Panel].Rgba, Rects[0].Color);
        Rects.Clear();
        k.NavVisible = true;
        Assert.True(k.Tile(0, 0, 100, 40, true, focused));
        Assert.Equal(t[UiToken.FocusFill].Rgba, Rects[0].Color);
        Assert.Equal(t[UiToken.Edge].Rgba, Rects[1].Color);
        Assert.Contains(Rects, r => r.Color == t[UiToken.SelectedBar].Rgba && r.X1 - r.X0 == 3);  // the selected row's bar
        Rects.Clear();
        var hovered = new UiItem(0, 0, 100, 40, true, false, false, false, true, false, false, false);
        k.Tile(0, 0, 100, 40, false, hovered);
        Assert.Equal(t[UiToken.Hover].Rgba, Rects[0].Color);
    }

    [Fact]
    public void TheEmptyStateSitsAtTheListsPadding()
    {
        var k = new UiKit();
        var ui = new UiDraw();
        k.Begin(ui);
        Assert.False(k.EmptyState(new UiRect(100, 200, 600, 400), "No item matches", "Try another word."));  // no button asked
        Assert.Equal(("No item matches", 139f, 236f), Texts[0]);  // 5 + 34 in, 2 + 34 down (the Mods and Commands pages)
        Assert.Equal("Try another word.", Texts[1].Text);
        Assert.True(Texts[1].Y > Texts[0].Y);
    }

    [Fact]
    public void AnInspectorTopWithAPictureIsTheSameHeadWithThePictureInItsMotif()
    {
        var k = new UiKit();
        var ui = new UiDraw();
        k.Begin(ui);
        var info = new UiRect(1299, 154, 549, 804);
        // a game icon this build lacks: Kiln's emblem (three diamonds) in the motif, the rule, the caption and the heading
        var y = k.InspectorTop(info, "kit.test.missing", "Stored stack", "Iron Bars");
        List<(float, float, float, float, uint)> rects = [.. Rects];
        List<(string, float, float)> texts = [.. Texts];
        Assert.Equal(["STORED STACK", "Iron Bars"], texts.Select(t => t.Item1));
        // no picture: the emblem in the same place, the same head
        Rects.Clear();
        Texts.Clear();
        Assert.Equal(y, k.InspectorTop(info, (UiImage?)null, "Stored stack", "Iron Bars"));
        Assert.Equal(rects, Rects);
        Assert.Equal(texts, Texts);
        Assert.Empty(Images);
        // a picture: its art fitted in the motif's 61-unit square instead of the emblem, the rest the same
        Rects.Clear();
        Texts.Clear();
        var picture = new UiImage { Handle = 0x5150, Width = 256, Height = 256 };  // a PNG of the mod's (Ui.LoadImage)
        Assert.Equal(y, k.InspectorTop(info, picture, "Stored stack", "Iron Bars"));
        Assert.Equal([(picture.Handle, 61f, 61f)], Images);
        Assert.Equal(texts, Texts);
        Assert.Equal(rects.Count - 3, Rects.Count);  // the emblem's three diamonds are not drawn
        Assert.Equal(rects[^1], Rects[^1]);          // the warm rule under the motif
        Assert.Throws<ArgumentNullException>(() => k.InspectorTop(info, picture, null!, "x"));
        picture.Dispose();
        // a freed picture draws nothing: the emblem stands in for it
        Rects.Clear();
        Images.Clear();
        k.InspectorTop(info, picture, "Stored stack", "Iron Bars");
        Assert.Empty(Images);
        Assert.Equal(rects, Rects);
    }

    [Fact]
    public void ABadgesWidthIsTheOneBadgeGivesIt()
    {
        var k = new UiKit();
        var ui = new UiDraw();
        k.Begin(ui);
        // 9-unit padding twice, the 11-unit glyph, a 7-unit gap and the words at 17 units (the fake measures 0.5 em a letter)
        Assert.Equal(36 + 3 * 17 * 0.5f, k.BadgeWidth("Low"), 3);
        Assert.Equal(500 - k.BadgeWidth("Low"), k.Badge(500, 40, "Low", UiTone.Warn), 3);
        k.Scale = 2;
        Assert.Equal(72 + 3 * 17 * 0.5f, k.BadgeWidth("Low"), 3);
        Assert.Throws<ArgumentNullException>(() => k.BadgeWidth(null!));
    }

    private static readonly List<(string Text, float X0, float X1)> Badges = [];
    private static (float X0, float X1) _placed;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Place(float x0, float y0, float x1, float y1) => _placed = (x0, x1);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint StateBadge(NativeStr text, uint tone, uint flags)
    {
        Badges.Add((text.ToString(), _placed.X0, _placed.X1));
        return 0;
    }

    [Fact]
    public void ABadgeFitsItsWordsAtTheLargestTextScaleOrCutsThem()
    {
        // the Ledger's "1 missing" at 140 % text ran past its frame: kiln.ui.widgets draws a badge's words at 17 units times
        // the player's text scale, and the kit sized the frame at 17 units
        var k = new UiKit();
        k.Begin(new UiDraw());
        var large = UiGameLook.Defaults();
        large.TextScale = 1.4f;
        k.Tokens = new UiTokens(large);
        Assert.Equal(36 + 9 * 17 * 1.4f * 0.5f, k.BadgeWidth("1 missing"), 3);  // the fake measures 0.5 em a letter
        var widgets = (WidgetsNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(WidgetsNative.Table));
        widgets->Header = new ServiceHeader { Size = (uint)sizeof(WidgetsNative.Table), Version = 1 };
        widgets->Place = &Place;
        widgets->Badge = &StateBadge;
        FakeUiTable.Other[WidgetsNative.Service] = (nint)widgets;
        WidgetsNative.ResetForTests();
        Badges.Clear();
        try
        {
            var left = k.Badge(1145, 190, "1 missing", UiTone.Bad);
            Assert.Equal(1145 - k.BadgeWidth("1 missing"), left, 3);
            Assert.Equal(("1 missing", left, 1145f), Badges[^1]);  // the frame placed around all of its words
            // no room for them: the words cut with "…", the frame within the room
            left = k.Badge(1145, 190, "1 missing", UiTone.Bad, maxWidth: 90);
            Assert.True(1145 - left <= 90, $"{1145 - left}");
            Assert.EndsWith("…", Badges[^1].Text);
            Assert.Equal(k.BadgeWidth(Badges[^1].Text), 1145 - left, 3);
            // room enough: whole
            k.Badge(1145, 190, "1 missing", UiTone.Bad, maxWidth: 400);
            Assert.Equal("1 missing", Badges[^1].Text);
            // the book's head: a counter badge never runs into the title
            k.Tokens = new UiTokens(large);
            k.BookHead(new UiRect(0, 0, 600, 800), "Bound chests", "3 missing chests out of reach", UiTone.Bad);
            var (text, x0, x1) = Badges[^1];
            var titleEnd = 33 + "BOUND CHESTS".Length * 46 * 0.5f;
            Assert.True(x0 >= titleEnd + 24, $"badge at {x0}, title to {titleEnd}");
            Assert.Equal(600 - 33, x1);
            Assert.EndsWith("…", text);
        }
        finally
        {
            FakeUiTable.Other.Remove(WidgetsNative.Service);
            WidgetsNative.ResetForTests();
            NativeMemory.Free(widgets);
        }
    }

    [Fact]
    public void AKitKeepsAsManyWrappedParagraphsAsItIsAskedTo()
    {
        // 512 by default: past that it starts over; Kiln's What's new window asks for every paragraph one frame wraps, so its
        // notes are not wrapped again every frame
        var ui = new UiDraw();
        foreach (var (kept, again) in new[] { (0, false), (2048, true) })
        {
            var k = kept == 0 ? new UiKit() : new UiKit { WrapsKept = kept };
            k.Begin(ui);
            var first = k.Wrap("note 0", GameTextStyle.UiBody, 20, 400);
            for (var i = 1; i < 600; i++) k.Wrap("note " + i, GameTextStyle.UiBody, 20, 400);
            Assert.Equal(again, ReferenceEquals(first, k.Wrap("note 0", GameTextStyle.UiBody, 20, 400)));
        }
    }

    [Fact]
    public void AnItemSlotWithoutKilnUiWidgetsDrawsNothing()
    {
        var k = new UiKit();
        k.Begin(new UiDraw());
        Assert.False(k.ItemSlot(0, 0, 54, 54, null, true, default, corner: "12"));
        Assert.Empty(Rects);
    }

    [Fact]
    public void AModsIconIsKilnsImage()
    {
        var img = ModIcons.Image(ModIcons.Default("kiln"));
        Assert.NotNull(img);
        Assert.True(img.KilnOwned);
        var handle = img.Handle;
        img.Dispose();  // a mod's Dispose of the shared picture frees nothing
        Assert.Equal(handle, img.Handle);
        Assert.DoesNotContain(handle, Freed);
        Assert.Same(img, ModIcons.Image(ModIcons.Default("kiln")));
        Assert.Throws<ArgumentNullException>(() => ModIcons.Image(null!));
    }

    [Fact]
    public void TheGamesArtIsAnImageOnceItIsReady()
    {
        var ready = UiGameLook.ArtAt("kit.test.ready");
        Assert.NotNull(ready);
        var img = ready.Image;
        Assert.NotNull(img);
        Assert.Equal(64, img.Width);
        Assert.Same(img, UiGameLook.ArtAt("kit.test.ready")!.Image);  // one image per picture
        img.Dispose();
        Assert.Equal(99ul, img.Handle);  // Kiln's: never freed by a mod
        Assert.Empty(Freed);
        Assert.Null(UiGameLook.ArtAt("kit.test.loading")!.Image);
    }

    // ---- the fakes ----

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static ulong ImageLoad(ulong owner, void* data, nuint len) => ++_nextImage;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte ImageSize(ulong h, uint* w, uint* hh)
    {
        *w = 256;
        *hh = 256;
        return 1;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void ImageFree(ulong h) => Freed.Add(h);

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Image(ulong h, float w, float hh) => Images.Add((h, w, hh));

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void GetItem(UiNative.Item* it)
    {
        var size = it->Size;
        *it = _item;
        it->Size = size;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte Selectable(NativeStr label, byte selected, uint flags, float w, float h) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void DrawRect(uint layer, float x0, float y0, float x1, float y1, uint c, float r, float t) => Rects.Add((x0, y0, x1, y1, c));

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int NoTokens(ThemeNative.Tokens* t) => 1;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int PushTokens(ThemeNative.Override* o) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Pop() { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int NoScale(ThemeNative.Scale* s) => 1;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Text(uint style, float x, float y, NativeStr text, float size, uint flags, uint layer)
    {
        Texts.Add((text.ToString(), x, y));
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void TextSize(uint style, NativeStr text, float size, float* w, float* h)
    {
        var px = size > 0 ? size : 20;
        *w = (int)text.Len * px * 0.5f;
        *h = px * 1.2f;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int NoArt(uint art, ThemeNative.Art* a) => 1;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int ArtPath(NativeStr path, ThemeNative.Art* a)
    {
        var p = path.ToString();
        var size = a->Size;
        *a = default;
        a->Size = size;
        if (p == "kit.test.ready")
        {
            a->State = 2;
            a->Image = 99;
            a->Width = a->Height = 64;
        }
        else a->State = 1;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int NineSlice(ulong image, ThemeNative.NineSlice* d) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Sound(uint s)
    {
        Sounds.Add(s);
        return 0;
    }
}
