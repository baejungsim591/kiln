// SPDX-License-Identifier: MIT
// The kit's thin scroll rail (UiKit.ScrollRail): the rail and the game's gold thumb beside a child region that scrolls without
// a scrollbar of its own (the Keys, Server, Tools, Conflicts and Commands pages, a mod's UiKit body). The wheel, the keyboard
// and the controller scroll such a region through Dear ImGui as they always did; the player can also grab the thumb and drag
// it (the list follows in proportion to the thumb's travel) and click the track above or below it (a page up or down), the
// way kiln.ui.widgets' UiScrollList rail already works. The rail reads the pointer and the left button (UiDraw.Pointer,
// UiDraw.ButtonHeld) rather than adding an item of its own, so navigation never lands on it. A press counts only while the
// window that draws the rail is the hovered one (UiNative.IsWindowHovered, kiln.ui's is_window_hovered), so a window lying
// over the strip, such as a confirmation dialog, takes it; a kiln.ui without that slot leaves the raw pointer to decide, as
// before. The rail scrolls the region through the one call kiln.ui has for that, SetScrollHereY: an empty one-pixel item is
// put at the place whose middle-of-view scroll is wanted (the spacing Dear ImGui adds to an item's place cancels at the
// middle), and the window takes the scroll at its next frame.
#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

/// <summary>The rail's arithmetic: the thumb's length and place, the scroll a thumb place stands for, a page, and the place of
/// the item that makes a window scroll to a position.</summary>
internal static class ScrollRailMath
{
    /// <summary>A click on the track scrolls this share of the track (a page, a little over for the eye to follow).</summary>
    internal const float PageShare = 0.9f;

    /// <summary>The thumb's length on a track <paramref name="track"/> long: the track over the content's length, at least
    /// <paramref name="minThumb"/>, never longer than the track.</summary>
    internal static float ThumbLength(float track, float scrollMax, float minThumb) =>
        Math.Min(track, Math.Max(minThumb, track * track / (track + scrollMax)));

    /// <summary>The thumb's top when the region is scrolled to <paramref name="scroll"/> of <paramref name="scrollMax"/>.</summary>
    internal static float ThumbTop(float y0, float track, float thumb, float scroll, float scrollMax) =>
        y0 + (track - thumb) * Math.Clamp(scroll / scrollMax, 0f, 1f);

    /// <summary>The scroll for a thumb whose top is <paramref name="thumbOffset"/> below the track's top: the thumb's travel is
    /// the whole range.</summary>
    internal static float ScrollFor(float thumbOffset, float track, float thumb, float scrollMax)
    {
        var travel = track - thumb;
        return travel > 0 ? Math.Clamp(thumbOffset / travel, 0f, 1f) * scrollMax : 0;
    }

    /// <summary>One page up (<paramref name="direction"/> -1) or down (1) from <paramref name="scroll"/>.</summary>
    internal static float Page(float scroll, float scrollMax, float track, int direction) =>
        Math.Clamp(scroll + direction * track * PageShare, 0f, scrollMax);

    /// <summary>Where (window-local, scroll included) a one-pixel item must be for SetScrollHereY at the middle of the view to
    /// scroll a window <paramref name="windowHeight"/> tall to <paramref name="scroll"/>.</summary>
    internal static float AnchorY(float scroll, float windowHeight) => scroll + windowHeight / 2 - 0.5f;
}

public sealed partial class UiKit
{
    // The left button as the kit's rails saw it this frame and the frame before, and the drag that began on a thumb
    // (the rail's place and where on the thumb it was taken).
    private ulong _railFrame;
    private bool _railDown, _railWasDown;
    private (float X, float Y0, float Grab)? _railDrag;

    /// <summary>The thin scroll rail with the game's gold thumb at <paramref name="x"/> (its left) beside a region you scroll
    /// yourself, from <paramref name="y0"/> to <paramref name="y1"/>; nothing when <paramref name="scrollMax"/> is 0. Call it
    /// last inside the region's own child window (<c>BeginChild</c> with <see cref="UiWindowFlags.NoScrollbar"/>),
    /// with the region's <see cref="UiCursor.ScrollY"/> and <see cref="UiCursor.ScrollMaxY"/>: the player can then drag the
    /// thumb and click the track above or below it to page, as on Kiln's own pages (the mouse wheel and navigation scroll the
    /// region as ever). On a frame it scrolls the region it leaves the cursor inside the region's content. A rail called
    /// elsewhere (the cursor's window is not the one with that scroll) is drawn and does nothing more. A <see
    /// cref="UiScrollList"/> draws its own.</summary>
    public void ScrollRail(float x, float y0, float y1, float scroll, float scrollMax)
    {
        if (!(scrollMax > 0.5f) || !(y1 > y0))
        {
            _railDrag = null;
            return;
        }
        var w = U(4);
        var track = y1 - y0;
        var thumb = ScrollRailMath.ThumbLength(track, scrollMax, U(36));
        var shown = RailInput(x, w, y0, y1, thumb, scroll, scrollMax);
        Rect(x, y0, x + w, y1, TokenColor(UiToken.Field));
        var t = ScrollRailMath.ThumbTop(y0, track, thumb, shown, scrollMax);
        var art = UiGameLook.Art(UiArt.ScrollThumb);
        if (!(art is { State: UiArtState.Ready } && Draw.NineSlice(art, x - U(2), t, x + w + U(2), t + thumb, TokenColor(UiToken.ScrollThumb))))
            Rect(x, t, x + w, t + thumb, TokenColor(UiToken.ScrollThumb));
    }

    // The pointer's part: a press on the thumb grabs it (it keeps its place under the pointer, held and moved anywhere), a
    // press on the track beside it pages. Answers the scroll the thumb shows this frame (the drag's, ahead of the window's
    // own by the frame it takes to apply it).
    private float RailInput(float x, float w, float y0, float y1, float thumb, float scroll, float scrollMax)
    {
        var ui = Draw;
        var frame = ui.FrameNumber;
        var down = ui.ButtonHeld();
        if (frame == 0 || frame != _railFrame)
        {
            // a frame the kit's rails were not asked in before (a page left and back): a button found down is not known to
            // have been pressed here
            _railWasDown = frame == 0 || frame == _railFrame + 1 ? _railDown : down;
            (_railDown, _railFrame) = (down, frame);
        }
        if (!_railDown) _railDrag = null;
        var pointer = ui.Pointer;
        var track = y1 - y0;
        if (_railDrag is { } grab && Math.Abs(grab.X - x) < 1 && Math.Abs(grab.Y0 - y0) < 1)
        {
            if (pointer is not { } p) return scroll;
            var want = ScrollRailMath.ScrollFor(p.Y - y0 - grab.Grab, track, thumb, scrollMax);
            return ScrollRegion(scroll, scrollMax, want) ? want : scroll;
        }
        if (!_railDown || _railWasDown || pointer is not { } q) return scroll;
        // the strip a press counts in is wider than the rail: a thumb 4 units wide is a poor target
        if (q.X < x - U(4) || q.X > x + w + U(4) || q.Y < y0 || q.Y > y1) return scroll;
        // a press counts only when the window that draws the rail is the one under the pointer: a window lying over the strip
        // (a confirmation dialog) takes it. Asked at the press, never on another frame. A kiln.ui without the slot cannot
        // say: the raw pointer decides, as it did before the slot existed.
        if (UiNative.IsWindowHovered() == false) return scroll;
        var top = ScrollRailMath.ThumbTop(y0, track, thumb, scroll, scrollMax);
        if (q.Y >= top && q.Y <= top + thumb)
        {
            _railDrag = (x, y0, q.Y - top);
            return scroll;
        }
        var page = ScrollRailMath.Page(scroll, scrollMax, track, q.Y < top ? -1 : 1);
        return ScrollRegion(scroll, scrollMax, page) ? page : scroll;
    }

    // Scrolls the cursor's window to `target` when it is the rail's region (the range and the place the caller reads are the
    // window's); false when it is not.
    private bool ScrollRegion(float scroll, float scrollMax, float target)
    {
        var ui = Draw;
        if (!ui.HasLayout) return false;
        var c = ui.Cursor;
        if (Math.Abs(c.ScrollMaxY - scrollMax) > 1 || Math.Abs(c.ScrollY - scroll) > 1) return false;
        ScrollTo(c, target);
        return true;
    }

    /// <summary>Scrolls the cursor's window to <paramref name="target"/> pixels (Kiln's own pages: a new search starts at the top).
    /// Call it inside the window, after its last item.</summary>
    internal void ScrollTo(float target)
    {
        var ui = Draw;
        if (ui.HasLayout) ScrollTo(ui.Cursor, target);
    }

    private void ScrollTo(UiCursor c, float target)
    {
        target = Math.Clamp(target, 0f, Math.Max(0f, c.ScrollMaxY));
        if (Math.Abs(target - c.ScrollY) < 0.5f) return;
        var ui = Draw;
        ui.SetCursor(c.X, ScrollRailMath.AnchorY(target, c.WindowHeight));
        ui.Space(1, 1);
        ui.ScrollHere(0.5f);
    }
}
