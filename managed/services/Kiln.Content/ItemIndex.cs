// SPDX-License-Identifier: MIT
using System.Globalization;
using System.Text.Json.Nodes;

namespace Kiln;

/// <summary>The server's item index (null-item): <c>"@kilnItems"</c> in the content document, which tells a Kiln client the id, mod,
/// name and root game item of every item the server defines, so that a client lacking one answers a copy of its real kind
/// ("Missing mod item", the null item on the real item's own base) and names it and its mod in the tooltip. A client of an earlier
/// build ignores the key (every <c>@</c> key is skipped), and the client removes it before the document is applied.</summary>
internal static class ItemIndex
{
    internal const string Key = "@kilnItems";
    internal const int MaxRows = 20_000, MaxName = 64, MaxHops = 8;

    /// <summary>The items the index lists, from <paramref name="defs"/>: a mod's item or a placeholder, in the server world, registered
    /// or orphaned (the server still answers its id), sorted by id. Pure: <paramref name="isGame"/>, <paramref name="gameByName"/> and
    /// <paramref name="modName"/> are what the server knows of the game and the mods.</summary>
    internal static JsonObject? Build(IEnumerable<ContentDefinition> defs, Func<uint, bool> isGame, Func<string, uint?> gameByName,
        Func<string, string?> modName, out int dropped)
    {
        dropped = 0;
        var items = defs.Where(d => d.Kind == ContentKind.Items && d.Worlds.Contains("server") && d.State is "registered" or "orphaned" &&
                                    (d.IsPlaceholder || d.Mod != null) && d.Id != MissingItem.Id)
            .GroupBy(d => d.Id).Select(g => g.First()).OrderBy(d => d.Id).ToList();
        if (items.Count == 0) return null;
        var byId = items.ToDictionary(d => d.Id);
        var byName = new Dictionary<string, ContentDefinition>(StringComparer.OrdinalIgnoreCase);
        foreach (var d in items) byName.TryAdd(d.Name, d);
        var mods = new List<string>();
        var rows = new JsonArray();
        foreach (var d in items)
        {
            if (rows.Count >= MaxRows) { dropped = items.Count - MaxRows; break; }
            var mod = d.Mod is { Length: > 0 } m ? m : null;
            var at = -1;
            if (mod != null && (at = mods.IndexOf(mod)) < 0) { mods.Add(mod); at = mods.Count - 1; }
            var name = d.DefinitionJson is { } json && MissingContent.DisplayOf(json) is { Length: > 0 } shown ? shown : d.Name;
            rows.Add(new JsonArray(d.Id, at, Cut(name), Root(d, byId, byName, isGame, gameByName)));
        }
        var modList = new JsonArray();
        foreach (var m in mods) modList.Add(new JsonObject { ["id"] = m, ["name"] = Cut(modName(m) ?? m) });
        return new JsonObject { ["format"] = 1, ["mods"] = modList, ["items"] = rows };
    }

    /// <summary>The game item an item is built on: its <c>"base"</c> followed through the definitions (at most
    /// <see cref="MaxHops"/>) until it names a game item or an id no definition has. 0: no base, one that does not resolve, or a loop.</summary>
    internal static uint Root(ContentDefinition d, IReadOnlyDictionary<uint, ContentDefinition> byId,
        IReadOnlyDictionary<string, ContentDefinition> byName, Func<uint, bool> isGame, Func<string, uint?> gameByName)
    {
        var at = d;
        for (var hop = 0; hop < MaxHops; hop++)
        {
            var text = at.DefinitionJson is { } json ? BaseOf(json) : null;
            if (text is null) return 0;
            uint id;
            if (Guid.TryParse(text, out var guid)) id = NewContent.IdOf(guid);
            else if (text.StartsWith("0x", StringComparison.OrdinalIgnoreCase) && uint.TryParse(text.AsSpan(2), NumberStyles.HexNumber, CultureInfo.InvariantCulture, out var hex)) id = hex;
            else if (byName.TryGetValue(text, out var named)) id = named.Id;
            else if (gameByName(text) is { } game) id = game;
            else return 0;
            if (isGame(id) || !byId.TryGetValue(id, out var next)) return id;
            at = next;
        }
        return 0;
    }

    private static string? BaseOf(string json)
    {
        try { return (JsonNode.Parse(json) as JsonObject)?["base"] is JsonValue v && v.TryGetValue<string>(out var s) && s.Length > 0 ? s : null; }
        catch (System.Text.Json.JsonException) { return null; }
    }

    /// <summary>At most <see cref="MaxName"/> characters (a surrogate pair is not cut in two).</summary>
    internal static string Cut(string s) =>
        s.Length <= MaxName ? s : s.AsSpan(0, char.IsHighSurrogate(s[MaxName - 1]) ? MaxName - 1 : MaxName).ToString();
}
