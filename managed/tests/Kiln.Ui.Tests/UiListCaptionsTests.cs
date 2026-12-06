// SPDX-License-Identifier: MIT
// Section captions in a scroll list (UiListCaptions.cs): the caption rows the list hands kiln.ui in its state (sorted, no
// repeats or negatives, a pinned array kept across Begin), and UiDraw.ListCaption's row with KILN_UI_ROW_CAPTION. The
// selection stepping over them is kiln.ui's (native/services/ui/tests/list_scroll_test.cpp captions()).
using Xunit;

#pragma warning disable KILNX033

namespace Kiln.WidgetsTests;

public sealed unsafe partial class WidgetsTests
{
    [Fact]
    public void AListHandsKiln_uiItsCaptionRowsSorted()
    {
        var list = new UiScrollList();
        Assert.Empty(list.Captions);
        Assert.True(list.Native->Captions == null);
        list.SetCaptions([12, 0, 5, 5, -3]);
        Assert.Equal([0, 5, 12], list.Captions);
        Assert.True(list.IsCaption(5) && list.IsCaption(0) && list.IsCaption(12));
        Assert.False(list.IsCaption(1) || list.IsCaption(-3) || list.IsCaption(13));
        var s = list.Native;
        Assert.Equal(3u, s->CaptionCount);
        Assert.Equal([0u, 5u, 12u], new[] { s->Captions[0], s->Captions[1], s->Captions[2] });
        // the array stays where kiln.ui reads it (pinned) through a collection
        var at = (nint)s->Captions;
        GC.Collect();
        GC.WaitForPendingFinalizers();
        Assert.Equal(at, (nint)list.Native->Captions);
        Assert.Equal(5u, list.Native->Captions[1]);
        // none again
        list.SetCaptions(null);
        Assert.True(list.Native->Captions == null);
        Assert.Equal(0u, list.Native->CaptionCount);
        list.SetCaptions([]);
        Assert.Empty(list.Captions);
    }

    [Fact]
    public void AListCaptionIsACaptionRowWithItsWords()
    {
        _ui.ListCaption("Weapons", "12");
        Assert.Equal("row |0", Last);
        Assert.Equal(WidgetsNative.RowCaption, _row.RowFlags);
        Assert.Equal("Weapons", _row.Title.ToString());
        Assert.Equal("12", _row.Trailing.ToString());
        _ui.ListCaption("Armour");
        Assert.Equal("", _row.Trailing.ToString());
        Assert.Throws<ArgumentNullException>(() => _ui.ListCaption(null!));
    }
}
