// SPDX-License-Identifier: MIT
// The item picker (0.2.0-dev.32.23): a search box over a scroll list of the game's items with their icons and names in the
// player's language, grouped under category captions, on any client (GameItemCatalog: the game's own data, so a client that
// joined another's world has every item too). Built from the kit's own pieces: SearchField, UiScrollList with section
// captions, ListRow with Ui.ItemImage, ListCaption. Mouse, keyboard and controller: Y / Ctrl+F to the search box, the d-pad
// and the arrows through the rows (the captions skipped), A / Enter / a click picks; Enter in the search box picks the
// selected row. Render thread.
using System.Diagnostics.CodeAnalysis;
using System.Globalization;

#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

/// <summary>What <see cref="UiItemPicker.Draw"/> saw this frame.</summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public enum UiItemPickerResult
{
    /// <summary>Nothing to act on.</summary>
    None = 0,
    /// <summary>The selection moved (keys, d-pad, a search): <see cref="UiItemPicker.Selection"/> is another item (a preview
    /// of yours may follow it).</summary>
    Moved = 1,
    /// <summary>An item was picked (a click, A, Enter): <see cref="UiItemPicker.Picked"/>.</summary>
    Picked = 2,
}

/// <summary>
/// A searchable item picker in the game's look: a search box over a list of the game's items (and mods' new ones) with their
/// icons and names in the player's language, under category captions. It works on every client, a joined player's too
/// (<see cref="GameItemCatalog"/>: the game's own data, nothing from the server). Keep one per picker (a field) and draw it
/// each frame into the space left in your window or panel; <see cref="Draw"/> answers <see cref="UiItemPickerResult.Picked"/>
/// with the item in <see cref="Picked"/>. The search matches the name, the English name and the debug name, word by word.
/// Since 0.2.0-dev.32.23.
/// </summary>
/// <example><code>
/// private readonly UiItemPicker _picker = new() { Filter = i => i.Category is ItemCategory.Materials };
/// ...
/// if (_picker.Draw(ui, "ledger.item") == UiItemPickerResult.Picked) Track(_picker.Picked);
/// </code></example>
[ClientOnly]
[RenderThread]
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed class UiItemPicker
{
    private readonly UiScrollList _list = new();
    private string _search = "";
    private Func<GameItemEntry, bool>? _filter;
    private bool _group = true;
    private (string Search, long Revision, Func<GameItemEntry, bool>? Filter, bool Group, bool Ready, int Language)? _builtFor;
    private Row[] _rows = [];
    private int _matches;
    private ItemId _selected;

    // a row of the list: a caption (Item null) or an item
    private readonly record struct Row(GameItemEntry? Item, string Caption, int Count);

    /// <summary>Which items it offers (null: every named item, <see cref="GameItemCatalog.Named"/>). Set it again to change it.</summary>
    public Func<GameItemEntry, bool>? Filter
    {
        get => _filter;
        set => _filter = value;
    }

    /// <summary>The rows are grouped under their categories' captions (the default); false: one list by name, the category
    /// as each row's second line.</summary>
    public bool GroupByCategory
    {
        get => _group;
        set => _group = value;
    }

    /// <summary>The search box's text (set it to search from code).</summary>
    public string Search
    {
        get => _search;
        set => _search = value ?? "";
    }

    /// <summary>The item picked last (<see cref="UiItemPickerResult.Picked"/>), <see cref="ItemId"/> 0 before any.</summary>
    public ItemId Picked { get; private set; }

    /// <summary>The selected row's item (the keys, the d-pad and clicks move it), or null.</summary>
    public GameItemEntry? Selection => _list.Selected >= 0 && _list.Selected < _rows.Length ? _rows[_list.Selected].Item : null;

    /// <summary>Selects <paramref name="item"/> (when it is listed) and scrolls it into view at the next <see cref="Draw"/>:
    /// the item your setting holds now.</summary>
    public void Select(ItemId item)
    {
        _selected = item;
        _builtFor = null;
    }

    /// <summary>The items listed now (the search and the filter applied), in their order.</summary>
    public IReadOnlyList<GameItemEntry> Shown => _rows.Where(r => r.Item is not null).Select(r => r.Item!).ToArray();

    /// <summary>
    /// Draws the picker at the cursor into the space left: the search box (<paramref name="placeholder"/> while empty; null:
    /// "Search items" in the player's language), then the list, <paramref name="rowUnits"/> UI units a row. While the game's
    /// items are read it says so; with nothing to list, that nothing matches.
    /// </summary>
    public UiItemPickerResult Draw(UiDraw ui, string id, string? placeholder = null, float rowUnits = 64)
    {
        ArgumentNullException.ThrowIfNull(ui);
        ArgumentNullException.ThrowIfNull(id);
        var result = UiItemPickerResult.None;
        var search = _search;
        var changed = ui.SearchField("##" + id + ".search", ref search, placeholder ?? KilnText.T("widgets.items.search"),
            new UiWidgetOptions { Width = -1 });
        var submitted = ui.LastWidget.Submitted;
        if (changed)
        {
            _search = search;
            _list.ScrollToTop();
        }
        var before = Selection?.Id;
        Rebuild();
        if (_rows.Length == 0)
        {
            _ = ui.InfoLine(KilnText.T(GameItemCatalog.Ready ? "widgets.items.none" : "widgets.items.loading"));
            return result;
        }
        if (submitted && Selection is { } chosen)
        {
            Picked = chosen.Id;
            result = UiItemPickerResult.Picked;
        }
        if (_list.Begin(ui, id + ".list", _rows.Length, rowUnits))
        {
            foreach (var i in _list.Visible)
            {
                if (i < 0 || i >= _rows.Length) continue;
                var r = _rows[i];
                if (r.Item is not { } e)
                {
                    ui.ListCaption(r.Caption, r.Count.ToString(CultureInfo.CurrentCulture));
                    continue;
                }
                var row = new UiRowContent
                {
                    Title = e.DisplayName, Icon = Ui.ItemImage(e.Id), Subtitle = _group ? null : CategoryName(e.Category),
                };
                if (ui.ListRow("##" + id + ".item" + e.Id.Value.ToString(CultureInfo.InvariantCulture), row, new UiWidgetOptions { Selected = i == _list.Selected }))
                {
                    _list.Selected = i;
                    Picked = e.Id;
                    result = UiItemPickerResult.Picked;
                }
            }
            _list.End();
        }
        _selected = Selection?.Id ?? default;
        if (result == UiItemPickerResult.None && Selection?.Id != before) result = UiItemPickerResult.Moved;
        return result;
    }

    // the rows for the search, the filter and the catalog as they are now (made again only when one of them changed)
    private void Rebuild()
    {
        var key = (_search, GameItemCatalog.Revision, _filter, _group, GameItemCatalog.Ready, KilnText.Generation);
        if (_builtFor == key) return;
        _builtFor = key;
        var items = GameItemCatalog.Search(_search).Where(e => _filter is null || _filter(e)).ToList();
        _matches = items.Count;
        var rows = new List<Row>(items.Count + 20);
        var captions = new List<int>();
        if (_group)
        {
            foreach (var g in items.GroupBy(e => e.Category))
            {
                captions.Add(rows.Count);
                var list = g.ToList();
                rows.Add(new Row(null, CategoryName(g.Key), list.Count));
                rows.AddRange(list.Select(e => new Row(e, "", 0)));
            }
        }
        else
        {
            var culture = CultureInfo.CurrentCulture;
            rows.AddRange(items.OrderBy(e => e.DisplayName, StringComparer.Create(culture, ignoreCase: true)).Select(e => new Row(e, "", 0)));
        }
        _rows = [.. rows];
        _list.SetCaptions(captions);
        var at = _selected.Value == 0 ? -1 : Array.FindIndex(_rows, r => r.Item?.Id == _selected);
        if (at >= 0)
        {
            _list.Selected = at;
            _list.Reveal();
        }
        else if (_list.Selected >= _rows.Length || (_list.Selected >= 0 && _rows[_list.Selected].Item is null)) _list.ScrollToTop();
    }

    /// <summary>How many items the search and the filter leave.</summary>
    public int Count
    {
        get
        {
            Rebuild();
            return _matches;
        }
    }

    /// <summary>The caption rows of the list now (tests).</summary>
    internal IReadOnlyList<int> Captions() => _list.Captions;

    // the game's categories as the player reads them (Kiln's creative menu's names)
    private static readonly Dictionary<ItemCategory, string> CategoryKeys = new()
    {
        [ItemCategory.Materials] = "creative.category.materials", [ItemCategory.BuildTools] = "creative.category.building",
        [ItemCategory.Consumables] = "creative.category.consumables", [ItemCategory.Ammunition] = "creative.category.ammunition",
        [ItemCategory.Weapons] = "creative.category.weapons", [ItemCategory.Equipment] = "creative.category.equipment",
        [ItemCategory.Tools] = "creative.category.tools", [ItemCategory.Instrument] = "creative.category.instruments",
        [ItemCategory.FishingRod] = "creative.category.fishing", [ItemCategory.WeaponGem] = "creative.category.gems",
        [ItemCategory.ColorPalette] = "creative.category.palettes", [ItemCategory.AnimalFood] = "creative.category.animal_food",
        [ItemCategory.Collectibles] = "creative.category.collectibles", [ItemCategory.Blueprints] = "creative.category.blueprints",
        [ItemCategory.Currency] = "creative.category.currency", [ItemCategory.Customization] = "creative.category.customization",
    };

    /// <summary>A category's name in the player's language ("Other" for none).</summary>
    internal static string CategoryName(ItemCategory? c) =>
        KilnText.T(c is { } v && CategoryKeys.TryGetValue(v, out var key) ? key : "widgets.items.other");
}
