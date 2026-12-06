// SPDX-License-Identifier: MIT
using System.Text.Json.Nodes;

namespace Kiln.Admin;

internal static partial class Ops
{
    static partial void RegisterItems(Bridge bridge, Logger log)
    {
        if (!Items.Available) return;
        // Lua contract: {entity} -> {inventories[{link, entity, category, slots[{item, count, pide}]}], generic, available}
        bridge.Register("inventory", req =>
        {
            var player = RequirePlayer(req);
            var c = Items.Read(player.Entity) ?? throw new AdminError("This player has no readable inventory.");
            var mod = ModItemNames();
            var inventories = new JsonArray();
            for (var i = 0; i < c.Inventories.Count; i++)
            {
                var (entity, category) = c.Inventories[i];
                var slots = new JsonArray();
                foreach (var s in c.Slots.Where(s => (uint)(s.Slot.Value & 0xFFFFFFFF) == entity.Value))
                {
                    var o = new JsonObject { ["item"] = s.Item.Value, ["count"] = s.Count };
                    if (!s.ItemEntity.IsNone) o["pide"] = s.ItemEntity.Value;
                    if (s.IsGear) { o["level"] = s.Level; o["rarity"] = s.Rarity?.ToString(); o["equipped"] = s.IsEquipped; }
                    var info = s.Item.IsNone ? null : Items.Get(s.Item);
                    if (info is not null) o["name"] = ItemName(info, mod);
                    if (!s.Item.IsNone) o["displayName"] = info is not null ? ItemDisplayName(info, mod) : s.DisplayName;
                    slots.Add(o);
                }
                inventories.Add(new JsonObject { ["link"] = i + 1, ["entity"] = entity.Value, ["category"] = category.ToString(), ["slots"] = slots });
            }
            return new JsonObject { ["inventories"] = inventories, ["generic"] = c.GenericSlots, ["available"] = c.AvailableSlots };
        });
        // Lua contract: {entity, item, count, maxStack?} -> {given, requested, stacks}; Kiln adds gear {level?, rarity?}.
        bridge.RegisterAsync("give_item", async req =>
        {
            var player = RequirePlayer(req);
            var id = (uint)Number(req, "item");
            var count = (int)Number(req, "count");
            if (count < 1 || count > 100000) throw new AdminError("count must be 1 to 100000");
            if (Items.Get(new ItemId(id)) is null) throw new AdminError($"unknown item {id}");
            Gear? gear = null;
            if (req["level"] is not null || req["rarity"] is not null)
            {
                int? level = req["level"] is null ? null : (int)Number(req, "level");
                ItemRarity? rarity = req["rarity"]?.GetValue<string>() is { } r
                    ? Enum.TryParse<ItemRarity>(r, ignoreCase: true, out var rr) ? rr : throw new AdminError($"unknown rarity {r}")
                    : null;
                gear = new Gear(level, rarity);
            }
            var result = await Items.Give(player.Entity, new ItemId(id), count, gear, GiveOptions.Notify);
            if (!result.Succeeded) throw new AdminError(result.Message.Length > 0 ? result.Message : result.Status.ToString());
            return new JsonObject
            {
                ["given"] = result.Done, ["requested"] = result.Requested, ["stacks"] = result.Changes.Count,
                ["status"] = result.Status.ToString(),
            };
        });
        // {q, ids?} -> [{id, name, debug, gear, category, rarity, maxStack, levelMin, levelMax, blueprint}]: name is what
        // players see (a mod item's own display name too), debug the game's debug name; a mod item is also found by its
        // display name. The fields after gear are since 0.2.0-dev.31.34 (the admin pages' item picker shows them).
        bridge.Register("item_search", req =>
        {
            var q = req["q"]?.GetValue<string>() ?? throw new AdminError("q required");
            var mod = ModItemNames();
            var hits = MergeItemSearch(ItemsCalled(q, mod), req["ids"], Items.Get);
            return new JsonArray([.. hits.Select(i => (JsonNode)ItemHitJson(i, mod))]);
        });
    }

    private const int ItemSearchLimit = 50;

    /// <summary>The items found by a text, as the admin pages search them (item_search, content_search): by the name
    /// players see or the debug name (Items.Search), then a mod's items by the names their definitions give them. At
    /// most 50.</summary>
    internal static List<ItemInfo> ItemsCalled(string q, IReadOnlyDictionary<string, string> modNames)
    {
        var hits = Items.Search(q, ItemSearchLimit).ToList();
        foreach (var (debug, shown) in modNames)
            if (hits.Count < ItemSearchLimit && shown.Contains(q.Trim(), StringComparison.OrdinalIgnoreCase) && Items.Lookup(debug) is { } extra &&
                !hits.Any(h => h.Id == extra.Id))
                hits.Add(extra);
        return hits;
    }

    /// <summary>The client can also match translated names. Resolve its candidate ids against this world's items and
    /// interleave both ranked lists so that neither a common translation nor a broad server query hides the other.</summary>
    internal static IReadOnlyList<ItemInfo> MergeItemSearch(IReadOnlyList<ItemInfo> text, JsonNode? ids, Func<ItemId, ItemInfo?> lookup)
    {
        if (ids is null) return text;
        if (ids is not JsonArray candidates || candidates.Count > ItemSearchLimit)
            throw new AdminError($"ids must be a list of at most {ItemSearchLimit} item ids");

        var localized = new List<ItemInfo>();
        var seen = new HashSet<ItemId>();
        foreach (var node in candidates)
        {
            if (node is not JsonValue value || !value.TryGetValue<uint>(out var n) || n == 0)
                throw new AdminError("ids must contain positive 32-bit item ids");
            var id = new ItemId(n);
            if (seen.Add(id) && lookup(id) is { } item) localized.Add(item);
        }
        if (localized.Count == 0) return text;

        var merged = new List<ItemInfo>();
        for (var i = 0; i < Math.Max(localized.Count, text.Count); i++)
        {
            if (i < localized.Count) merged.Add(localized[i]);
            if (i < text.Count) merged.Add(text[i]);
        }
        return merged.DistinctBy(i => i.Id).Take(ItemSearchLimit).ToList();
    }

    /// <summary>One item_search hit. <c>category</c> and <c>rarity</c> are the enums' names (ItemCategory, ItemRarity); a
    /// value a game update added that they do not name yet is its number as text.</summary>
    internal static JsonObject ItemHitJson(ItemInfo i, IReadOnlyDictionary<string, string> modNames) => new()
    {
        ["id"] = i.Id.Value, ["name"] = ItemName(i, modNames), ["debug"] = i.Name, ["gear"] = i.IsGear,
        ["category"] = EnumName(i.Category), ["rarity"] = EnumName(i.Rarity), ["maxStack"] = i.MaxStack,
        ["levelMin"] = i.LevelMin, ["levelMax"] = i.LevelMax, ["blueprint"] = i.IsBlueprint,
        ["displayName"] = ItemDisplayName(i, modNames),
    };

    /// <summary>What players call an item: the name of the catalog Kiln ships, else the name its mod's definition gives
    /// it. Null where nobody has a name for it (the caller then sends none, or the debug name where an op always did).
    /// Since 0.2.0-dev.31.35 <see cref="ItemInfo.DisplayName"/> is never null: a name only made from the debug name
    /// (<see cref="DisplayNameSource.Derived"/>) counts as none here.</summary>
    internal static string? ItemShownName(ItemInfo i, IReadOnlyDictionary<string, string> modNames) =>
        i.DisplayNameSource != DisplayNameSource.Derived ? i.DisplayName : modNames.GetValueOrDefault(i.Name) is { Length: > 0 } mod ? mod : null;

    private static string EnumName<T>(T value) where T : struct, Enum =>
        Enum.IsDefined(value) ? value.ToString() : Convert.ToInt64(value, System.Globalization.CultureInfo.InvariantCulture).ToString(System.Globalization.CultureInfo.InvariantCulture);

    /// <summary>Display names of the items mods define (kiln.content definitions: displayName, else the English or
    /// every-language name in texts), by debug name. Empty without kiln.content.</summary>
    private static Dictionary<string, string> ModItemNames()
    {
        var names = new Dictionary<string, string>(StringComparer.Ordinal);
        try
        {
            if (!Content.Available || JsonNode.Parse(NewContent.DefinitionsJson()) is not JsonArray defs) return names;
            foreach (var d in defs.OfType<JsonObject>())
            {
                if (d["kind"]?.GetValue<string>() != "item" || d["name"]?.GetValue<string>() is not { Length: > 0 } debug) continue;
                var texts = d["definition"]?["texts"] as JsonObject;
                var shown = Text(d["displayName"]) ?? Text(texts?["en"]?["name"]) ?? Text(texts?["*"]?["name"]);
                if (shown != null) names[debug] = shown;
            }
        }
        catch (Exception e) when (e is NotSupportedException or System.Text.Json.JsonException or InvalidOperationException or FileNotFoundException or TypeLoadException)
        {
        }
        return names;

        static string? Text(JsonNode? n) => n is JsonValue v && v.TryGetValue<string>(out var t) && t.Length > 0 ? t : null;
    }

    /// <summary>What players call an item, never null and never its debug name as it stands (since 0.2.0-dev.31.35; the
    /// <c>displayName</c> of item_search hits and inventory slots): <see cref="ItemInfo.DisplayName"/> (the game's text,
    /// Kiln's shipped name, the name the mod's definition gives), with the mods' definition names by debug name before a
    /// name made from the debug name (<see cref="DisplayNames.FromDebugName"/>).</summary>
    internal static string ItemDisplayName(ItemInfo i, IReadOnlyDictionary<string, string> modNames) =>
        i.DisplayNameSource == DisplayNameSource.Derived && modNames.GetValueOrDefault(i.Name) is { Length: > 0 } mod ? mod : i.DisplayName;

    /// <summary>The <c>name</c> of item_search hits and inventory slots, as before 0.2.0-dev.31.35: a name a source has
    /// (<see cref="ItemInfo.DisplayName"/> unless it is only derived), else the mods' definition name by debug name, else
    /// the debug name itself (<c>displayName</c> is the one that is never a debug name).</summary>
    internal static string ItemName(ItemInfo i, IReadOnlyDictionary<string, string> modNames) => ItemShownName(i, modNames) ?? i.Name;
}
