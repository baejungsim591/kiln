// SPDX-License-Identifier: MIT
// GameItemCatalog (0.2.0-dev.32.24): the items this game knows, read from its own data, for an item picker anywhere: in the
// main menu, on the host, and on a client that joined another's world, where Items.All is empty (kiln.items has no world
// registry there) and the server sends nothing. Built from what Kiln already reads on every game client:
//  - the ids: GameNames (every ItemInfo resource of the game's data through kiln.assets, and kiln.content's new items listed
//    with them);
//  - the names: ItemNames' chain (the game's own text in the player's language -> the English name Kiln ships -> a mod's name
//    for a new item -> one made from the debug name), and the shipped English name besides for search;
//  - the category: the world's registry where there is one (Items.Get), else the shipped catalog's (Data/items.tsv);
//  - the icons are Kiln.Ui's (Ui.ItemImage), by id.
// The list is made once on a worker (thousands of name reads never run in a frame) and made again when the player's text
// language changes or the texts that were still being read when it was made are in. Any thread; never waits.
using System.Diagnostics.CodeAnalysis;
using System.Globalization;

#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

/// <summary>An item of <see cref="GameItemCatalog"/>: the game's own or a mod's new item, as this game knows it.</summary>
/// <param name="Id">The item's id.</param>
/// <param name="DisplayName">Its name for players, never null or empty: the game's text in the player's language where the
/// game has one, else the English name Kiln ships, a mod's name for its new item, or a name made from the debug name.</param>
/// <param name="EnglishName">The English name Kiln ships for it, or null (a mod's new item; an item the game has no text
/// for). Search matches it too, so an English word finds an item in any language.</param>
/// <param name="Category">Its category, or null when neither the world nor the shipped catalog has one (a mod's new item on
/// a joined client).</param>
/// <param name="DebugName">The game's debug name ("Material_T1_Wood_Logs") where Kiln knows it, or null.</param>
/// <param name="Named">The name is a real one (the game's, Kiln's English, a mod's), not one made from the debug name: the
/// items a player knows. <see cref="GameItemCatalog.Named"/> lists these.</param>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public sealed record GameItemEntry(ItemId Id, string DisplayName, string? EnglishName, ItemCategory? Category, string? DebugName, bool Named)
{
    private readonly string? _displayName = DisplayName;

    /// <summary>The item's name for players, never null or empty, including when initialized or copied with an empty
    /// name: in that case a name is made from <see cref="DebugName"/> or <see cref="Id"/>.</summary>
    public string DisplayName
    {
        get => string.IsNullOrEmpty(_displayName) ? DisplayNames.Derived(DebugName, $"item_{Id.Value:x8}") : _displayName;
        init => _displayName = value;
    }

    /// <summary>Whether every word of <paramref name="search"/> (split at spaces; case and accents ignored) is in the
    /// item's name, its English name or its debug name. An empty search matches every item.</summary>
    public bool Matches(string? search) => GameItemCatalog.Matches(this, GameItemCatalog.Words(search));
}

/// <summary>
/// The items this game knows, from its own data: the game's items and mods' new items with their names in the player's
/// language, categories and ids, on the host, in the main menu and on a client that joined another's world alike (where
/// <see cref="Items.All"/> is empty). For a searchable item picker on any client; its icons are <c>Ui.ItemImage(id)</c>.
/// UiKit's <c>UiItemPicker</c> draws one. Empty until the game's data is read (a few seconds after the game starts;
/// <see cref="Ready"/>); any thread, never waits. Since 0.2.0-dev.32.24.
/// </summary>
[Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
public static class GameItemCatalog
{
    private sealed record Built(GameItemEntry[] All, GameItemEntry[] Named, Dictionary<uint, GameItemEntry> ById, string Language,
        bool TextsIn, long Revision);

    private static readonly object Gate = new();
    private static Built? _built;
    private static Task? _building;
    private static long _revision;

    /// <summary>Tests: the ids to list instead of the game's (null: the game's), and whether the player's texts count as read.</summary>
    internal static Func<(IReadOnlyCollection<uint> Game, IReadOnlyCollection<uint> New)?>? IdsOverride;
    internal static Func<bool>? TextsInOverride;
    internal static bool Synchronous;  // tests: build on the asking thread

    /// <summary>The list is made (the game's data was read). Asking starts the read.</summary>
    public static bool Ready => Current() is not null;

    /// <summary>Every item, sorted by category (the game's order; none last) and then by name in the player's language;
    /// empty until <see cref="Ready"/>.</summary>
    public static IReadOnlyList<GameItemEntry> All => Current()?.All ?? [];

    /// <summary>The items with a real name (<see cref="GameItemEntry.Named"/>): what a picker offers. Same order as
    /// <see cref="All"/>.</summary>
    public static IReadOnlyList<GameItemEntry> Named => Current()?.Named ?? [];

    /// <summary>Counts up each time the list is made again (another text language, the texts read): a cached filter of yours
    /// is out of date when it changed.</summary>
    public static long Revision => Current()?.Revision ?? 0;

    /// <summary>The item with this id, or null (not an item of this game, or the list is not made yet).</summary>
    public static GameItemEntry? Get(ItemId id) => Current() is { } b && b.ById.TryGetValue(id.Value, out var e) ? e : null;

    /// <summary>The named items (<see cref="Named"/>) that match <paramref name="search"/> (<see cref="GameItemEntry.Matches"/>),
    /// in the list's order, optionally of one <paramref name="category"/> only.</summary>
    public static IReadOnlyList<GameItemEntry> Search(string? search, ItemCategory? category = null)
    {
        var words = Words(search);
        return Named.Where(e => (category is null || e.Category == category) && Matches(e, words)).ToArray();
    }

    // ---- making the list ----

    private static Built? Current()
    {
        Built? b;
        lock (Gate)
        {
            b = _built;
            if (b is not null && b.Language == GameNames.Language && (b.TextsIn || !TextsIn(b.Language))) return b;
            if (_building is null)
            {
                if (Synchronous) _building = Task.CompletedTask;
                else _building = Task.Run(Build);
            }
        }
        if (Synchronous) Build();
        lock (Gate) return _built ?? b;  // the old list while the new one is made
    }

    private static bool TextsIn(string language) =>
        TextsInOverride?.Invoke() ?? GameTextStore.TryGet(GameTextStore.Resolve(language)) is { Texts: not null };

    private static void Build()
    {
        Built? made = null;
        try
        {
            if ((IdsOverride is { } o ? o() : GameNames.ItemIds(wait: !Synchronous)) is { } ids)
            {
                var language = GameNames.Language;
                var textsIn = TextsIn(language);
                var all = new List<GameItemEntry>(ids.Game.Count + ids.New.Count);
                foreach (var id in ids.Game.Concat(ids.New).Distinct())
                    if (id != 0) all.Add(Entry(id, language));
                var culture = CultureOf(language);
                all.Sort((a, b) =>
                {
                    var c = Order(a.Category).CompareTo(Order(b.Category));
                    if (c == 0) c = string.Compare(a.DisplayName, b.DisplayName, culture, CompareOptions.IgnoreCase);
                    return c != 0 ? c : a.Id.Value.CompareTo(b.Id.Value);
                });
                var arr = all.ToArray();
                made = new Built(arr, arr.Where(e => e.Named).ToArray(), arr.ToDictionary(e => e.Id.Value), language, textsIn,
                    Interlocked.Increment(ref _revision));
            }
        }
        catch (Exception e) when (e is not OutOfMemoryException)
        {
            Backend.Current.Log(0, LogLevel.Debug, $"Kiln.Items: the item catalog could not be made: {e.Message}");
        }
        lock (Gate)
        {
            if (made is not null) _built = made;
            _building = null;
        }
    }

    private static GameItemEntry Entry(uint id, string language)
    {
        var row = ItemCatalog.ShippedRow(id);
        var debug = row is { Debug.Length: > 0 } r ? r.Debug : null;
        var (name, source) = ItemNames.Of(id, null, debug, language);
        return new GameItemEntry(new ItemId(id), name, row is { Name.Length: > 0 } n ? n.Name : null, CategoryOf(id, row?.Category), debug,
            source != DisplayNameSource.Derived);
    }

    private static ItemCategory? CategoryOf(uint id, string? shipped)
    {
        try
        {
            if (Items.Get(new ItemId(id)) is { } info) return info.Category;
        }
        catch (Exception e) when (e is InvalidOperationException or ArgumentException or NotSupportedException or KilnUnavailableException)
        {
            // the shipped catalog's below
        }
        return Enum.TryParse<ItemCategory>(shipped, ignoreCase: false, out var c) && Enum.IsDefined(c) ? c : null;
    }

    // the game's category order, items with none last
    private static int Order(ItemCategory? c) => c is { } v ? (int)v : int.MaxValue;

    private static CultureInfo CultureOf(string language)
    {
        try
        {
            return CultureInfo.GetCultureInfo(language);
        }
        catch (CultureNotFoundException)
        {
            return CultureInfo.InvariantCulture;
        }
    }

    // ---- search ----

    /// <summary>The words of a search (split at white space), empty for none.</summary>
    internal static string[] Words(string? search) =>
        string.IsNullOrWhiteSpace(search) ? [] : search.Split((char[]?)null, StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries);

    /// <summary>Every word in the item's name, English name or debug name (case and accents ignored).</summary>
    internal static bool Matches(GameItemEntry e, string[] words)
    {
        foreach (var w in words)
            if (!Has(e.DisplayName, w) && !Has(e.EnglishName, w) && !Has(e.DebugName, w)) return false;
        return true;
    }

    private static bool Has(string? text, string word) =>
        text is not null && CultureInfo.InvariantCulture.CompareInfo.IndexOf(text, word, CompareOptions.IgnoreCase | CompareOptions.IgnoreNonSpace) >= 0;

    /// <summary>Forgets the list (tests).</summary>
    internal static void ResetForTests()
    {
        lock (Gate)
        {
            _built = null;
            _building = null;
            IdsOverride = null;
            TextsInOverride = null;
            Synchronous = false;
        }
    }
}
