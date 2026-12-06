// SPDX-License-Identifier: MIT
// The client's item catalog (Kiln.Items GameItemCatalog) and UiKit's item picker (UiItemPicker.cs): the items listed from the
// game's own ids (here a few of the shipped catalog's, as a client without a world has them), their names, categories and
// order, the real names apart from the made ones, the search by name, English name and debug name; the picker's rows over the
// fake kiln.ui.widgets table (WidgetsTests): category captions the selection skips, a click or Enter picks.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033

namespace Kiln.WidgetsTests;

internal static class CatalogSeed
{
    // from Data/items.tsv: a mana potion (Consumables), a hammer (Weapons), wood logs and copper ore (Materials), a beard
    // (Customization, no name of its own) and an id the game does not have
    public const uint Potion = 3087876, Hammer = 7015425, Logs = 722268629, Ore = 731732847, Beard = 3039438419, Unknown = 0xdead;

    public static void Use(params uint[] ids)
    {
        GameItemCatalog.ResetForTests();
        GameItemCatalog.Synchronous = true;
        GameItemCatalog.TextsInOverride = () => true;
        GameItemCatalog.IdsOverride = () => (ids, Array.Empty<uint>());
    }

    public static void Use() => Use(Potion, Hammer, Logs, Ore, Beard, Unknown);
}

[Collection(UiSerial.Name)]
public sealed class GameItemCatalogTests : IDisposable
{
    public GameItemCatalogTests() => CatalogSeed.Use();

    public void Dispose() => GameItemCatalog.ResetForTests();

    [Fact]
    public void TheGamesItemsAreListedByCategoryThenName()
    {
        Assert.True(GameItemCatalog.Ready);
        var all = GameItemCatalog.All;
        Assert.Equal(6, all.Count);
        // Customization 0, Weapons 2, Consumables 7, Materials 9 (by name), none last
        Assert.Equal([CatalogSeed.Beard, CatalogSeed.Hammer, CatalogSeed.Potion, CatalogSeed.Ore, CatalogSeed.Logs, CatalogSeed.Unknown],
            all.Select(e => e.Id.Value));
        var potion = GameItemCatalog.Get(new ItemId(CatalogSeed.Potion))!;
        Assert.Equal("Superior Mana Potion", potion.DisplayName);
        Assert.Equal("Superior Mana Potion", potion.EnglishName);
        Assert.Equal(ItemCategory.Consumables, potion.Category);
        Assert.Equal("Consumable_Potion_Mana_T5", potion.DebugName);
        Assert.True(potion.Named);
        Assert.Null(GameItemCatalog.Get(new ItemId(12345)));
        Assert.True(GameItemCatalog.Revision > 0);
    }

    [Fact]
    public void AnItemWithoutANameKeepsAMadeOneAndIsNotOffered()
    {
        var beard = GameItemCatalog.Get(new ItemId(CatalogSeed.Beard))!;
        Assert.False(beard.Named);
        Assert.False(string.IsNullOrEmpty(beard.DisplayName));  // never null or empty: made from the debug name
        Assert.Null(beard.EnglishName);
        var unknown = GameItemCatalog.Get(new ItemId(CatalogSeed.Unknown))!;
        Assert.False(unknown.Named);
        Assert.Null(unknown.Category);
        Assert.False(string.IsNullOrEmpty(unknown.DisplayName));
        Assert.DoesNotContain(GameItemCatalog.Named, e => e.Id.Value is CatalogSeed.Beard or CatalogSeed.Unknown);
        Assert.Equal(4, GameItemCatalog.Named.Count);
    }

    [Theory]
    [InlineData("mana", new[] { CatalogSeed.Potion })]
    [InlineData("MANA superior", new[] { CatalogSeed.Potion })]
    [InlineData("  cöpper ", new[] { CatalogSeed.Ore })]               // accents and case ignored
    [InlineData("T1_Wood", new[] { CatalogSeed.Logs })]                // the debug name
    [InlineData("", new[] { CatalogSeed.Hammer, CatalogSeed.Potion, CatalogSeed.Ore, CatalogSeed.Logs })]
    [InlineData("mana hammer", new uint[0])]                           // every word must match
    public void TheSearchMatchesEveryWordInAName(string search, uint[] found) =>
        Assert.Equal(found, GameItemCatalog.Search(search).Select(e => e.Id.Value));

    [Fact]
    public void TheSearchTakesACategory()
    {
        Assert.Equal([CatalogSeed.Ore, CatalogSeed.Logs], GameItemCatalog.Search(null, ItemCategory.Materials).Select(e => e.Id.Value));
        Assert.True(GameItemCatalog.Get(new ItemId(CatalogSeed.Ore))!.Matches("ore"));
        Assert.False(GameItemCatalog.Get(new ItemId(CatalogSeed.Ore))!.Matches("logs"));
    }

    [Fact]
    public void NothingIsListedUntilTheGamesDataIsRead()
    {
        GameItemCatalog.ResetForTests();
        GameItemCatalog.Synchronous = true;
        GameItemCatalog.IdsOverride = () => null;
        Assert.False(GameItemCatalog.Ready);
        Assert.Empty(GameItemCatalog.All);
        Assert.Empty(GameItemCatalog.Search("mana"));
        Assert.Equal(0, GameItemCatalog.Revision);
    }

    [Fact]
    public void TheListIsMadeAgainOnceThePlayersTextsAreIn()
    {
        var texts = false;
        GameItemCatalog.TextsInOverride = () => texts;
        GameItemCatalog.ResetForTests();
        CatalogSeed.Use();
        GameItemCatalog.TextsInOverride = () => texts;
        var first = GameItemCatalog.Revision;
        Assert.Equal(first, GameItemCatalog.Revision);  // still read: kept while the texts are not in
        texts = true;
        Assert.True(GameItemCatalog.Revision > first);
    }
}

public sealed unsafe partial class WidgetsTests
{
    private static string? _pickRow;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint PickRow(NativeStr id, WidgetsNative.Row* row, uint flags)
    {
        Log($"row {id}|{row->Title}|{row->RowFlags}|{flags}");
        return _pickRow is { } p && id.ToString() == p ? WidgetsNative.Clicked : 0u;
    }

    private UiItemPicker PickerOverCatalog()
    {
        CatalogSeed.Use();
        _table->ListRow = &PickRow;
        _pickRow = null;
        _listAnswer = new WidgetsNative.ListState { Selected = -2, First = 0, Last = 99, FirstFull = 0, LastFull = 99 };
        return new UiItemPicker();
    }

    private static string[] Rows()
    {
        lock (Calls) return Calls.Where(c => c.StartsWith("row ", StringComparison.Ordinal)).ToArray();
    }

    [Fact]
    public void ThePickerListsTheNamedItemsUnderTheirCategories()
    {
        try
        {
            var p = PickerOverCatalog();
            Assert.Equal(UiItemPickerResult.None, p.Draw(_ui, "ledger.item"));
            Assert.StartsWith("search ##ledger.item.search||", Calls.First(c => c.StartsWith("search ", StringComparison.Ordinal)), StringComparison.Ordinal);
            var rows = Rows();
            // three captions (Weapons, Consumables, Materials) and the four named items; the beard and the unknown id left out
            Assert.Equal(7, rows.Length);
            Assert.StartsWith("row |", rows[0], StringComparison.Ordinal);
            Assert.EndsWith($"|{WidgetsNative.RowCaption}|0", rows[0], StringComparison.Ordinal);
            Assert.Equal($"row ##ledger.item.item{CatalogSeed.Hammer}|Hammer Of The Piercing Gaze|0|0", rows[1]);
            Assert.EndsWith($"|{WidgetsNative.RowCaption}|0", rows[2], StringComparison.Ordinal);
            Assert.EndsWith($"|{WidgetsNative.RowCaption}|0", rows[4], StringComparison.Ordinal);
            Assert.Contains("|Copper Ore|", rows[5], StringComparison.Ordinal);
            Assert.Equal([0, 2, 4], p.Captions());
            Assert.Equal(4, p.Count);
            Assert.Equal(4, p.Shown.Count);
        }
        finally { GameItemCatalog.ResetForTests(); }
    }

    [Fact]
    public void AClickOrEnterPicksAndTheSearchNarrowsTheList()
    {
        try
        {
            var p = PickerOverCatalog();
            _pickRow = $"##ledger.item.item{CatalogSeed.Logs}";
            Assert.Equal(UiItemPickerResult.Picked, p.Draw(_ui, "ledger.item"));
            Assert.Equal(new ItemId(CatalogSeed.Logs), p.Picked);
            Assert.Equal(CatalogSeed.Logs, p.Selection?.Id.Value);
            // typing narrows it (no captions when one group is left, still one caption over it)
            _pickRow = null;
            _type = "copper";
            _answer = WidgetsNative.Changed;
            lock (Calls) Calls.Clear();
            p.Draw(_ui, "ledger.item");
            Assert.Equal("copper", p.Search);
            Assert.Equal([CatalogSeed.Ore], p.Shown.Select(e => e.Id.Value));
            // Enter in the search box picks the selected row
            _type = null;
            _answer = 0;
            _listAnswer = _listAnswer with { Selected = 1 };  // the d-pad moved onto the ore last frame
            Assert.Equal(UiItemPickerResult.Moved, p.Draw(_ui, "ledger.item"));
            _state = new WidgetsNative.State { Size = (uint)sizeof(WidgetsNative.State), Result = WidgetsNative.Submitted };
            Assert.Equal(UiItemPickerResult.Picked, p.Draw(_ui, "ledger.item"));
            Assert.Equal(new ItemId(CatalogSeed.Ore), p.Picked);
            // nothing matches: it says so
            p.Search = "zzz";
            _state = default;
            lock (Calls) Calls.Clear();
            Assert.Equal(UiItemPickerResult.None, p.Draw(_ui, "ledger.item"));
            Assert.Contains(Calls, c => c.StartsWith("tip No items match|", StringComparison.Ordinal));
        }
        finally { GameItemCatalog.ResetForTests(); }
    }

    [Fact]
    public void APickerFiltersSelectsAndListsWithoutCaptions()
    {
        try
        {
            var p = PickerOverCatalog();
            p.Filter = e => e.Category == ItemCategory.Materials;
            p.GroupByCategory = false;
            p.Select(new ItemId(CatalogSeed.Ore));
            p.Draw(_ui, "x");
            var rows = Rows();
            Assert.Equal(2, rows.Length);
            Assert.Contains("|Copper Ore|", rows[0], StringComparison.Ordinal);  // by name: Copper Ore, Wood Logs
            Assert.Contains("|Wood Logs|", rows[1], StringComparison.Ordinal);
            Assert.Empty(p.Captions());
            Assert.Equal(CatalogSeed.Ore, p.Selection?.Id.Value);
            Assert.Equal("Materials", UiItemPicker.CategoryName(ItemCategory.Materials));
            Assert.Equal("Other", UiItemPicker.CategoryName(null));
            // still reading the game's items
            CatalogSeed.Use();
            GameItemCatalog.IdsOverride = () => null;
            lock (Calls) Calls.Clear();
            var q = new UiItemPicker();
            q.Draw(_ui, "y");
            Assert.Contains(Calls, c => c.StartsWith("tip Reading the game", StringComparison.Ordinal));
        }
        finally { GameItemCatalog.ResetForTests(); }
    }
}
