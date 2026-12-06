// SPDX-License-Identifier: MIT
// Section captions in a scroll list (0.2.0-dev.32.24): group headers that scroll with the rows ("WEAPONS", "ARMOUR" over a
// stock list), drawn as the divider's caption and rule in the row's place, which the selection steps over (kiln.ui.widgets
// list_begin's KilnUiListState.captions, list_row's KILN_UI_ROW_CAPTION). The list keeps the caption rows in a pinned
// array kiln.ui reads during list_begin. Render thread.
using System.Diagnostics.CodeAnalysis;

#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

public sealed unsafe partial class UiScrollList
{
    private uint[] _captions = [];
    private uint[]? _pinned;

    /// <summary>
    /// Names the rows that are section captions (<see cref="UiDraw.ListCaption"/>): the arrows, the d-pad, free scrolling
    /// and <see cref="ScrollToTop"/> step over them, and a <see cref="Selected"/> set on one selects the row after it. Rows
    /// count captions too (<see cref="Count"/>, <see cref="Visible"/>): build one list of captions and items and give the
    /// caption rows here whenever it changes (null or empty: none). Kept until set again. Since 0.2.0-dev.32.24; on an
    /// older kiln.ui the captions are plain rows the selection can land on.
    /// </summary>
    /// <example><code>
    /// _list.SetCaptions(rows.Select((r, i) => (r, i)).Where(x => x.r.IsCaption).Select(x => x.i));
    /// if (_list.Begin(ui, "stock", rows.Count, 60))
    /// {
    ///     foreach (var i in _list.Visible)
    ///         if (_list.IsCaption(i)) ui.ListCaption(rows[i].Group, rows[i].Count.ToString());
    ///         else if (ui.ListRow("##s" + i, rows[i].Content, new() { Selected = i == _list.Selected })) _list.Selected = i;
    ///     _list.End();
    /// }
    /// </code></example>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void SetCaptions(IEnumerable<int>? rows)
    {
        var sorted = rows is null ? [] : rows.Where(r => r >= 0).Select(r => (uint)r).Distinct().Order().ToArray();
        _captions = sorted;
        ref var s = ref _state[0];
        if (sorted.Length == 0)
        {
            _pinned = null;
            s.Captions = null;
            s.CaptionCount = 0;
            return;
        }
        _pinned = GC.AllocateArray<uint>(sorted.Length, pinned: true);
        sorted.CopyTo(_pinned, 0);
        fixed (uint* p = _pinned) s.Captions = p;  // pinned array: the pointer stays valid while the list keeps it
        s.CaptionCount = (uint)sorted.Length;
    }

    /// <summary>Whether <paramref name="row"/> is a section caption (<see cref="SetCaptions"/>).</summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool IsCaption(int row) => row >= 0 && Array.BinarySearch(_captions, (uint)row) >= 0;

    /// <summary>The caption rows, ascending.</summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public IReadOnlyList<int> Captions => Array.ConvertAll(_captions, r => (int)r);
}

public sealed unsafe partial class UiDraw
{
    /// <summary>
    /// A section caption: inside a <see cref="UiScrollList"/>, the next row's place with the divider's look at its foot
    /// (<paramref name="caption"/> in gold capitals, the diamond-tipped rule, <paramref name="trailing"/> muted at its right
    /// end); it scrolls with the rows and is never focused, selected or clicked. Name its row in
    /// <see cref="UiScrollList.SetCaptions"/> so the selection steps over it. Outside a list it is
    /// <see cref="SectionDivider"/>. Since 0.2.0-dev.32.24 (an older kiln.ui draws a plain row). Experimental (KILNX033).
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void ListCaption(string caption, string? trailing = null)
    {
        ArgumentNullException.ThrowIfNull(caption);
        var w = W;
        if (w == null) return;
        var n = new WidgetsNative.Row
        {
            Size = (uint)sizeof(WidgetsNative.Row), Title = Utf8.Of(caption), Trailing = Utf8.Of(trailing), RowFlags = WidgetsNative.RowCaption,
        };
        w->ListRow(Utf8.Of(""), &n, 0);
    }
}
