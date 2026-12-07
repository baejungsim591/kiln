// SPDX-License-Identifier: MIT
// The kit's thin scroll rail (UiKit.ScrollRail), which the Keys page, the Server, Tools, Conflicts and Commands pages and a
// mod's UiKit body draw beside a child region without a scrollbar of its own: grabbing the thumb and dragging it scrolls
// the region in proportion, clicking the track beside it pages, the wheel (Dear ImGui's own) is left alone. Over a fake
// kiln.ui table that answers the cursor, the pointer and the held buttons the test scripts and applies a requested scroll
// the way ImGui does at the window's next Begin (SetScrollHereY: the last item's place less its ratio of the window), so
// the numbers below are the list's own scroll after each frame. A press counts only when kiln.ui's is_window_hovered says
// the rail's window is the hovered one (a dialog over the strip takes the press); a kiln.ui without that slot goes by the
// raw pointer, as before it.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033

namespace Kiln.ScrollRailTests;

[Collection(UiSerial.Name)]
public sealed unsafe class ScrollRailTests : IDisposable
{
    // The region: a child at (100, 200), 500 x 400, content 1000 tall (600 to scroll). At scale 1 its rail is the 4-pixel strip
    // at x = 588 over y = 206..594: the track is 388 long, the thumb 388 * 388 / (388 + 600) = 152.3 of it, its travel 235.7.
    private const float RailX = 588, Y0 = 206, Y1 = 594, Max = 600, WindowH = 400;
    private const float Track = Y1 - Y0, Thumb = Track * Track / (Track + Max), Travel = Track - Thumb;

    private static float _scroll, _scrollMax = Max, _anchorY, _anchorH, _ratio;
    private static float? _cursorMax;  // what the window under the cursor reports as its range, when it is not the rail's region's
    private static bool _requested;
    private static bool _hovered = true;  // what is_window_hovered answers: the rail's window is the hovered one
    private static int _hoverCalls;
    private static readonly List<string> Calls = [];
    private static readonly List<(float X0, float Y0, float X1, float Y1)> Rects = [];
    private static UiNative.Pointer _pointer;
    private static UiNative.TableDrag* _drag;

    private readonly IKilnBackend _previous;
    private readonly UiDraw _ui = new();
    private readonly UiKit _kit = new();
    private ulong _frame = 100;

    public ScrollRailTests()
    {
        _previous = Backend.Current;
        FakeUiTable.Install();
        ref var t3 = ref FakeUiTable.Table->Base;
        t3.GetCursor = &GetCursor;
        t3.SetCursorPos = &SetCursorPos;
        t3.SetScrollHereY = &ScrollHereY;
        t3.DrawRectIn = &DrawRectIn;
        FakeUiTable.Table->Base.Base.Base.Dummy = &Dummy;
        _drag = (UiNative.TableDrag*)NativeMemory.AllocZeroed((nuint)sizeof(UiNative.TableDrag));
        _drag->PointerFn = &PointerFn;
        UiNative.DragOverride = _drag;
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        (_scroll, _scrollMax, _cursorMax, _requested) = (0, Max, null, false);
        (_hovered, _hoverCalls) = (true, 0);
        _pointer = default;
        Calls.Clear();
        Rects.Clear();
    }

    public void Dispose()
    {
        UiNative.DragOverride = null;
        NativeMemory.Free(_drag);
        _drag = null;
        Backend.Current = _previous;
        UiNative.ResetForTests();
        FakeUiTable.Free();
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void GetCursor(UiNative.Cursor* c)
    {
        var size = c->Size;
        *c = default;
        c->Size = size;
        (c->X, c->Y, c->WindowX, c->WindowY, c->WindowWidth, c->WindowHeight) = (31, 1200, 100, 200, 500, WindowH);
        (c->ScrollY, c->ScrollMaxY, c->FontSize) = (_scroll, _cursorMax ?? _scrollMax, 16);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void SetCursorPos(float x, float y)
    {
        _anchorY = y;
        lock (Calls) Calls.Add($"cursor {x} {y}");
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Dummy(float w, float h)
    {
        _anchorH = h;
        lock (Calls) Calls.Add($"dummy {w} {h}");
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void ScrollHereY(float ratio)
    {
        (_ratio, _requested) = (ratio, true);
        lock (Calls) Calls.Add($"scrollhere {ratio}");
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void DrawRectIn(uint layer, float x0, float y0, float x1, float y1, uint c, float r, float t) => Rects.Add((x0, y0, x1, y1));

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte HoverFn()
    {
        ++_hoverCalls;
        return _hovered ? (byte)1 : (byte)0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte PointerFn(UiNative.Pointer* p)
    {
        var size = p->Size;
        *p = _pointer;
        p->Size = size;
        return 1;
    }

    // Dear ImGui's SetScrollHereY and the next frame's scroll: the target is the last item's top less the spacing, to its
    // bottom plus the spacing, by the ratio (the spacing is 8 here: it cancels at the middle), less the same ratio of the
    // window's height; clamped to the content.
    private static float Applied()
    {
        const float spacing = 8;
        var target = (_anchorY - spacing) * (1 - _ratio) + (_anchorY + _anchorH + spacing) * _ratio;
        return MathF.Round(Math.Clamp(target - _ratio * WindowH, 0, _scrollMax));
    }

    // One overlay frame: the pointer (null: none) and whether the left button is down, the kit's rail asked for this frame's
    // scroll; answers the list's scroll after the frame (what ImGui applied).
    private float Frame(float? x, float? y, bool down)
    {
        _pointer = new UiNative.Pointer { Flags = x is null ? 0 : UiNative.PointerValid, X = x ?? 0, Y = y ?? 0, Held = down ? 1u : 0 };
        _ui.Frame = new UiNative.Frame { Number = ++_frame, DpiScale = 1 };
        _kit.Begin(_ui);
        _requested = false;
        lock (Calls) Calls.Clear();
        Rects.Clear();
        _kit.ScrollRail(RailX, Y0, Y1, _scroll, _scrollMax);
        if (_requested) _scroll = Applied();
        return _scroll;
    }

    private static string[] Made()
    {
        lock (Calls) return [.. Calls];
    }

    // the thumb as the frame drew it (the last 4-pixel-wide strip the rail filled)
    private static (float Top, float Bottom) ThumbDrawn()
    {
        var r = Rects.Last(r => r.X0 >= RailX - 2 && r.X1 <= RailX + 6);
        return (r.Y0, r.Y1);
    }

    [Fact]
    public void TheThumbIsDrawnWhereTheScrollPutsIt()
    {
        Frame(null, null, false);
        var (top, bottom) = ThumbDrawn();
        Assert.Equal(Y0, top, 1);
        Assert.Equal(Thumb, bottom - top, 1);
        _scroll = Max / 2;
        Frame(null, null, false);
        Assert.Equal(Y0 + Travel / 2, ThumbDrawn().Top, 1);
    }

    [Fact]
    public void GrabbingTheThumbAndDraggingItMovesTheListInProportion()
    {
        Frame(590, Y0 + 44, false);                        // over the thumb, 44 pixels below its top
        Assert.Equal(0, Frame(590, Y0 + 44, true));        // pressed: grabbed, nothing moves yet
        Assert.Empty(Made());
        // 100 pixels down is 100 / travel of the whole range
        var want = 100 / Travel * Max;
        Assert.Equal(want, Frame(590, Y0 + 144, true), 1.5);
        Assert.Contains("scrollhere 0.5", Made());
        Assert.Equal(200 / Travel * Max, Frame(590, Y0 + 244, true), 1.5);
        // the thumb is under the pointer where it was grabbed, not where the list's last frame left it
        Assert.Equal(Y0 + 244 - 44, ThumbDrawn().Top, 1.5);
        // past either end the list stops there
        Assert.Equal(Max, Frame(590, 5000, true));
        Assert.Equal(0, Frame(590, -300, true));
        // the pointer may leave the rail's strip while the thumb is held
        Frame(590, Y0 + 144, true);
        Assert.Equal(want, Frame(250, Y0 + 144, true), 1.5);
    }

    [Fact]
    public void LettingGoEndsTheDrag()
    {
        Frame(590, Y0 + 20, false);
        Frame(590, Y0 + 20, true);
        var held = Frame(590, Y0 + 120, true);
        Assert.True(held > 100);
        Assert.Equal(held, Frame(590, Y0 + 120, false));   // released
        Assert.Equal(held, Frame(590, Y0 + 300, false));   // moving on does not drag
        Frame(590, Y0 + 300, true);                        // a new press below the thumb pages: it does not resume the drag
        Assert.True(_scroll > held);
        Assert.Equal(Max, Frame(590, Y0 + 100, true), 1);  // and moving held on the track drags nothing
    }

    [Fact]
    public void ClickingTheTrackPagesTowardsTheClick()
    {
        var page = Track * 0.9f;
        Frame(590, 500, false);                            // below the thumb (206..358)
        Assert.Equal(page, Frame(590, 500, true), 1.5);
        Frame(590, 500, false);
        Assert.Equal(page, _scroll, 1.5);                  // the button held on the track pages once, not every frame
        Frame(590, 500, true);
        Frame(590, 500, true);
        Assert.Equal(Max, _scroll, 1);                     // the next press pages on (to the end)
        Frame(590, 500, false);
        var below = Frame(590, 220, false);                // the thumb is down at the end now: above it pages up
        Assert.Equal(Max, below, 1);
        Assert.Equal(Max - page, Frame(590, 220, true), 1.5);
    }

    [Fact]
    public void TheWheelAndAHoverAreLeftToTheWindow()
    {
        // the wheel is ImGui's own: the list scrolls and the rail only follows it, asking nothing of the window
        foreach (var scroll in new float[] { 0, 60, 180, 420 })
        {
            _scroll = scroll;
            Frame(590, 300, false);
            Assert.Empty(Made());
            Assert.Equal(scroll, _scroll);
        }
        Frame(null, null, false);
        Assert.Empty(Made());
    }

    [Fact]
    public void APressThatBeganElsewhereDoesNotGrabTheRail()
    {
        Frame(300, 300, true);                             // held down over the list
        Frame(590, Y0 + 40, true);                         // and moved onto the thumb
        Assert.Equal(0, Frame(590, Y0 + 140, true));
        Assert.Empty(Made());
        // a press beside the rail's strip is not the rail's either
        Frame(540, Y0 + 40, false);
        Assert.Equal(0, Frame(540, Y0 + 40, true));
        Assert.Equal(0, Frame(540, Y0 + 200, true));
        Assert.Empty(Made());
        // and nothing without a pointer
        Frame(null, null, false);
        Assert.Equal(0, Frame(null, null, true));
    }

    [Fact]
    public void ARailBesideAnotherWindowIsOnlyDrawn()
    {
        // the cursor is another window's (its range is not the one the caller passed): nothing is scrolled in the wrong place
        _cursorMax = 40;
        Frame(590, Y0 + 20, false);
        Assert.Equal(0, Frame(590, Y0 + 20, true));
        Assert.Equal(0, Frame(590, Y0 + 200, true));
        Assert.Empty(Made());
        // nothing to scroll: no rail at all
        (_cursorMax, _scrollMax) = (null, 0);
        Frame(590, 300, false);
        Assert.Empty(Rects);
        Assert.Equal(0, Frame(590, 400, true));
    }

    [Fact]
    public void APressWhileTheRailsWindowIsNotTheHoveredOneDoesNothing()
    {
        // a confirmation dialog lies over the rail's strip: the press is the dialog's, not the list's
        UiNative.WindowHoveredOverride = &HoverFn;
        _hovered = false;
        Frame(590, Y0 + 44, false);                        // over the thumb
        Assert.Equal(0, Frame(590, Y0 + 44, true));        // pressed: not grabbed
        Assert.Equal(0, Frame(590, Y0 + 144, true));       // and moving held drags nothing
        Assert.Empty(Made());
        Frame(590, Y0 + 144, false);
        Frame(590, 500, false);                            // below the thumb
        Assert.Equal(0, Frame(590, 500, true));            // pressed: no page
        Assert.Empty(Made());
        // the dialog closes with the button still held: that press was not the rail's, and is not now
        _hovered = true;
        Assert.Equal(0, Frame(590, 500, true));
        Assert.Equal(0, Frame(590, Y0 + 44, true));
        Assert.Equal(0, Frame(590, Y0 + 144, true));
        Assert.Empty(Made());
        // a press once the window is hovered again is
        Frame(590, 500, false);
        Assert.Equal(Track * 0.9f, Frame(590, 500, true), 1.5);
    }

    [Fact]
    public void APressWhileTheRailsWindowIsHoveredWorksAsBefore()
    {
        UiNative.WindowHoveredOverride = &HoverFn;
        Frame(590, Y0 + 44, false);
        Assert.Equal(0, Frame(590, Y0 + 44, true));        // grabbed
        Assert.Equal(100 / Travel * Max, Frame(590, Y0 + 144, true), 1.5);
        Frame(590, Y0 + 144, false);                       // let go
        Frame(590, 590, false);
        Assert.True(Frame(590, 590, true) > 100);          // and a press on the track pages
        // the window is asked once per press that lands on the strip, never on an idle frame, a held button or a press elsewhere
        Assert.Equal(2, _hoverCalls);
        _hoverCalls = 0;
        Frame(300, 300, false);
        Frame(300, 300, true);
        Frame(null, null, false);
        Assert.Equal(0, _hoverCalls);
    }

    [Fact]
    public void ADragOnTheThumbGoesOnWhileAnotherWindowIsOverIt()
    {
        // the thumb was grabbed while the rail's window was the hovered one: the drag follows the pointer wherever it goes
        UiNative.WindowHoveredOverride = &HoverFn;
        Frame(590, Y0 + 44, false);
        Frame(590, Y0 + 44, true);
        _hovered = false;
        Assert.Equal(100 / Travel * Max, Frame(590, Y0 + 144, true), 1.5);
        Assert.Equal(1, _hoverCalls);
    }

    [Fact]
    public void AnOlderKilnUiWithoutIsWindowHoveredGoesByTheRawPointer()
    {
        // the fake table ends before the slot (a kiln-ui.dll older than 0.2.0-dev.32.28): the press counts as it did, and nothing is logged
        Assert.True(UiNative.WindowHoveredSlot == null);
        Assert.Null(UiNative.IsWindowHovered());
        _hovered = false;                                  // would refuse a press, were the slot there
        Frame(590, Y0 + 44, false);
        Frame(590, Y0 + 44, true);
        Assert.Equal(100 / Travel * Max, Frame(590, Y0 + 144, true), 1.5);
        Frame(590, Y0 + 144, false);
        Frame(590, 590, false);
        Assert.True(Frame(590, 590, true) > 100);
        Assert.Equal(0, _hoverCalls);
        Assert.Empty(((FakeUiTable.Backend)Backend.Current).Logs);
    }

    [Fact]
    public void TheSlotFollowsTheDrawScopesAndIsReadFromATableThatReachesIt()
    {
        Assert.Equal(1136, sizeof(UiNative.TableWindowHover));
        Assert.Equal(1128, (int)Marshal.OffsetOf<UiNative.TableWindowHover>(nameof(UiNative.TableWindowHover.IsWindowHoveredFn)));
        var small = FakeUiTable.Table;
        var big = (UiNative.TableWindowHover*)NativeMemory.AllocZeroed((nuint)sizeof(UiNative.TableWindowHover));
        try
        {
            Buffer.MemoryCopy(small, big, sizeof(UiNative.TableWindowHover), sizeof(UiNative.Table4));
            FakeUiTable.Table = (UiNative.Table4*)big;
            UiNative.ForgetTables();
            // a table that reaches the slot with nothing in it: no answer, the raw pointer
            ((UiNative.Table4*)big)->Base.Base.Base.Header.Size = (uint)sizeof(UiNative.TableWindowHover);
            Assert.Null(UiNative.IsWindowHovered());
            big->IsWindowHoveredFn = &HoverFn;
            _hovered = false;
            Assert.False(UiNative.IsWindowHovered());
            _hovered = true;
            Assert.True(UiNative.IsWindowHovered());
            Assert.Equal(2, _hoverCalls);
            // and the rail asks it
            _hovered = false;
            Frame(590, Y0 + 44, false);
            Assert.Equal(0, Frame(590, Y0 + 44, true));
            Assert.Equal(0, Frame(590, Y0 + 144, true));
            Assert.Empty(Made());
            // a table that stops short of the slot (its header size says so) has none
            ((UiNative.Table4*)big)->Base.Base.Base.Header.Size = (uint)sizeof(UiNative.TableWindowHover) - 8;
            Assert.Null(UiNative.IsWindowHovered());
        }
        finally
        {
            FakeUiTable.Table = small;
            UiNative.ForgetTables();
            NativeMemory.Free(big);
        }
    }

    [Fact]
    public void AButtonHeldWhenTheRailAppearsIsNoPress()
    {
        // a page not drawn for a while (another section): a button found down is not known to have been pressed on the thumb
        Frame(590, Y0 + 30, false);
        _frame += 50;
        Assert.Equal(0, Frame(590, Y0 + 30, true));
        Assert.Equal(0, Frame(590, Y0 + 130, true));
        Assert.Empty(Made());
        // a press after that is one
        Frame(590, Y0 + 30, false);
        Frame(590, Y0 + 30, true);
        Assert.True(Frame(590, Y0 + 130, true) > 100);
    }
}

public sealed class ScrollRailMathTests
{
    [Fact]
    public void TheThumbIsTheViewsShareOfTheContentNeverShorterThanTheLeastNorLongerThanTheTrack()
    {
        Assert.Equal(388 * 388f / (388 + 600), ScrollRailMath.ThumbLength(388, 600, 36), 3);
        Assert.Equal(36, ScrollRailMath.ThumbLength(388, 60_000, 36));  // a very long list: the least
        Assert.Equal(20, ScrollRailMath.ThumbLength(20, 5, 36));        // a track shorter than that: all of it
    }

    [Fact]
    public void AThumbsPlaceAndItsScrollAreEachOthersInverse()
    {
        const float y0 = 206, track = 388, max = 600;
        var thumb = ScrollRailMath.ThumbLength(track, max, 36);
        foreach (var scroll in new float[] { 0, 1, 77.5f, 300, 599, 600 })
        {
            var top = ScrollRailMath.ThumbTop(y0, track, thumb, scroll, max);
            Assert.Equal(scroll, ScrollRailMath.ScrollFor(top - y0, track, thumb, max), 2);
        }
        // past the ends it holds there; a thumb as long as its track has nowhere to go
        Assert.Equal(0, ScrollRailMath.ScrollFor(-40, track, thumb, max));
        Assert.Equal(max, ScrollRailMath.ScrollFor(9999, track, thumb, max));
        Assert.Equal(0, ScrollRailMath.ScrollFor(30, 388, 388, max));
    }

    [Fact]
    public void APageIsNearlyTheTrackAndStopsAtTheEnds()
    {
        Assert.Equal(349.2f, ScrollRailMath.Page(0, 600, 388, 1), 2);
        Assert.Equal(600, ScrollRailMath.Page(500, 600, 388, 1));
        Assert.Equal(0, ScrollRailMath.Page(100, 600, 388, -1));
        Assert.Equal(250.8f, ScrollRailMath.Page(600, 600, 388, -1), 2);
    }

    [Fact]
    public void TheAnchorIsHalfAViewBelowTheScrollItWants()
    {
        // ImGui scrolls so the item's middle is the view's middle: the item is at scroll + height / 2 (less half its pixel)
        Assert.Equal(200 - 0.5f, ScrollRailMath.AnchorY(0, 400), 3);
        Assert.Equal(700 - 0.5f, ScrollRailMath.AnchorY(500, 400), 3);
    }
}
