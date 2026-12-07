// SPDX-License-Identifier: MIT
// null-item: the server's item index ("@kilnItems", ItemIndex.Build): which definitions it lists, the mod and display names, the root game
// item each is built on (the base chain), and its limits. Pure: the game and mod lookups are given.
using System.Text.Json.Nodes;
using Xunit;

namespace Kiln.Contract.Tests;

public sealed class ItemIndexTests
{
    private const uint Sword = 0x1111_2222, Chest = 0x3333_4444;                          // game items
    private static readonly Dictionary<string, uint> GameNames = new(StringComparer.OrdinalIgnoreCase) { ["Weapon_Sword"] = Sword, ["Chest_Box"] = Chest };

    private static bool IsGame(uint id) => id is Sword or Chest;
    private static uint? ByName(string n) => GameNames.TryGetValue(n, out var id) ? id : null;
    private static string? ModName(string id) => id switch { "shaper" => "Kiln Shaper", "wands" => "Wands & More", _ => null };

    private static ContentDefinition Def(string name, string? mod, string? @base, uint? id = null, string state = "registered",
        string[]? worlds = null, ContentKind kind = ContentKind.Items, bool placeholder = false, string? display = null)
    {
        var guid = Guid.NewGuid();
        var body = new JsonObject { ["guid"] = guid.ToString("D"), ["name"] = name };
        if (@base is not null) body["base"] = @base;
        if (display is not null) body["displayName"] = display;
        return new ContentDefinition(kind, guid, id ?? NewContent.IdOf(guid), name, state, worlds ?? ["server", "client"], "mod", null)
        {
            Mod = mod, IsPlaceholder = placeholder, DefinitionJson = body.ToJsonString(),
        };
    }

    private static JsonObject? Index(IEnumerable<ContentDefinition> defs) => ItemIndex.Build(defs, IsGame, ByName, ModName, out _);

    private static (uint Id, int Mod, string Name, uint Root) Row(JsonNode? n) =>
        (n![0]!.GetValue<uint>(), n[1]!.GetValue<int>(), n[2]!.GetValue<string>(), n[3]!.GetValue<uint>());

    [Fact]
    public void The_index_lists_mod_items_sorted_by_id_with_mod_names_display_names_and_the_game_root()
    {
        var wand = Def("Frost_Wand", "shaper", "Weapon_Sword", id: 0x30, display: "Frost Wand");
        var plate = Def("Plate", "wands", "0x33334444", id: 0x10);
        var plain = Def("Plain", "shaper", "Chest_Box", id: 0x20);
        var index = Index([wand, plate, plain])!;
        Assert.Equal(1, index["format"]!.GetValue<int>());
        var mods = index["mods"]!.AsArray();
        Assert.Equal(["wands", "shaper"], mods.Select(m => m!["id"]!.GetValue<string>()));          // in order of first use by the sorted rows
        Assert.Equal(["Wands & More", "Kiln Shaper"], mods.Select(m => m!["name"]!.GetValue<string>()));
        var rows = index["items"]!.AsArray().Select(Row).ToArray();
        Assert.Equal([(0x10u, 0, "Plate", Chest), (0x20u, 1, "Plain", Chest), (0x30u, 1, "Frost Wand", Sword)], rows);
    }

    [Fact]
    public void The_display_name_comes_from_the_definition_then_its_name_and_is_cut_to_64_characters()
    {
        var texts = Def("Texty", "shaper", "Weapon_Sword", id: 1);
        var body = JsonNode.Parse(texts.DefinitionJson!)!.AsObject();
        body["texts"] = new JsonObject { ["en"] = new JsonObject { ["name"] = "From the texts" } };
        texts = texts with { DefinitionJson = body.ToJsonString() };
        var nameless = Def("Only_A_Name", "shaper", null, id: 2);
        var longName = Def("L", "shaper", null, id: 3, display: new string('x', 80));
        var pair = Def("P", "shaper", null, id: 4, display: new string('y', 63) + "\U0001F525");  // a surrogate pair across the cut
        var rows = Index([texts, nameless, longName, pair])!["items"]!.AsArray().Select(Row).ToArray();
        Assert.Equal("From the texts", rows[0].Name);
        Assert.Equal("Only_A_Name", rows[1].Name);
        Assert.Equal(new string('x', 64), rows[2].Name);
        Assert.Equal(new string('y', 63), rows[3].Name);
    }

    [Fact]
    public void The_root_follows_the_base_chain_by_guid_hex_and_name_to_a_game_item_and_is_0_when_it_does_not_resolve()
    {
        var root = Def("Root", "shaper", "Weapon_Sword");  // its id is its GUID's, as the game's is
        var byGuid = Def("ByGuid", "shaper", new Guid(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11).ToString(), id: 0x101);  // a GUID that is no definition: its id is the root
        var viaGuid = Def("ViaGuid", "shaper", root.Guid.ToString("D"), id: 0x102);
        var viaHex = Def("ViaHex", "shaper", $"0x{root.Id:x8}", id: 0x103);
        var viaName = Def("ViaName", "shaper", "root", id: 0x104);                  // a definition by name, case-insensitive
        var twoHops = Def("TwoHops", "shaper", "ViaName", id: 0x105);
        var unknown = Def("Unknown", "shaper", "No_Such_Item", id: 0x106);
        var none = Def("None", "shaper", null, id: 0x107);
        var loopA = Def("LoopA", "shaper", "LoopB", id: 0x108);
        var loopB = Def("LoopB", "shaper", "LoopA", id: 0x109);
        var rows = Index([root, byGuid, viaGuid, viaHex, viaName, twoHops, unknown, none, loopA, loopB])!["items"]!.AsArray().Select(Row).ToDictionary(r => r.Id);
        Assert.Equal(Sword, rows[root.Id].Root);
        Assert.Equal(NewContent.IdOf(new Guid(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11)), rows[0x101].Root);
        Assert.Equal(Sword, rows[0x102].Root);
        Assert.Equal(Sword, rows[0x103].Root);  // the hex id is a definition, so the chain goes on to the sword
        Assert.Equal(Sword, rows[0x104].Root);
        Assert.Equal(Sword, rows[0x105].Root);
        Assert.Equal(0u, rows[0x106].Root);
        Assert.Equal(0u, rows[0x107].Root);
        Assert.Equal(0u, rows[0x108].Root);
        Assert.Equal(0u, rows[0x109].Root);
    }

    [Fact]
    public void A_chain_of_more_than_8_hops_is_0_and_one_of_8_resolves()
    {
        ContentDefinition[] Chain(int length)
        {
            var defs = new List<ContentDefinition>();
            for (var i = 0; i < length; i++)
                defs.Add(Def($"Link{i}", "shaper", i == length - 1 ? "Weapon_Sword" : $"Link{i + 1}", id: (uint)(0x200 + i)));
            return defs.ToArray();
        }
        Assert.Equal(Sword, Row(Index(Chain(8))!["items"]![0]).Root);
        Assert.Equal(0u, Row(Index(Chain(9))!["items"]![0]).Root);
    }

    [Fact]
    public void Placeholders_are_listed_under_the_missing_mod_and_what_the_server_does_not_answer_is_not()
    {
        var placeholder = Def("[Missing: gone:wand]", "gone", "Weapon_Sword", id: 0x300, placeholder: true);
        var orphaned = Def("Orphan", "shaper", "Weapon_Sword", id: 0x301, state: "orphaned");
        var pending = Def("Pending", "shaper", "Weapon_Sword", id: 0x302, state: "pending");
        var clientOnly = Def("ClientOnly", "shaper", "Weapon_Sword", id: 0x303, worlds: ["client"]);
        var recipe = Def("Recipe", "shaper", null, id: 0x304, kind: ContentKind.Recipes);
        var noMod = Def("NoMod", null, "Weapon_Sword", id: 0x305);
        var nullItem = Def("Kiln_Unknown_Item", "kiln", "Weapon_Sword", id: MissingItem.Id);
        var twice = Def("Twice", "shaper", "Weapon_Sword", id: 0x306);
        var index = Index([placeholder, orphaned, pending, clientOnly, recipe, noMod, nullItem, twice, twice])!;
        Assert.Equal([0x300u, 0x301u, 0x306u], index["items"]!.AsArray().Select(r => Row(r).Id));
        var mods = index["mods"]!.AsArray();
        Assert.Equal("gone", mods[0]!["id"]!.GetValue<string>());
        Assert.Equal("gone", mods[0]!["name"]!.GetValue<string>());  // no installed mod of that id: its id is its name
        Assert.Null(Index([pending, recipe, noMod]));
    }

    [Fact]
    public void An_index_holds_20000_items_the_first_by_id_and_reports_the_rest()
    {
        var defs = Enumerable.Range(1, ItemIndex.MaxRows + 5).Select(i => Def("I" + i, "shaper", null, id: (uint)i)).Reverse().ToList();
        var index = ItemIndex.Build(defs, IsGame, ByName, ModName, out var dropped)!;
        var rows = index["items"]!.AsArray();
        Assert.Equal(ItemIndex.MaxRows, rows.Count);
        Assert.Equal(5, dropped);
        Assert.Equal(1u, Row(rows[0]).Id);
        Assert.Equal((uint)ItemIndex.MaxRows, Row(rows[^1]).Id);
    }

    [Fact]
    public void The_same_definitions_give_the_same_document()
    {
        var a = Def("A", "shaper", "Weapon_Sword", id: 5);
        var b = Def("B", "wands", "Chest_Box", id: 6);
        Assert.Equal(Index([a, b])!.ToJsonString(), Index([b, a])!.ToJsonString());  // the content state's hash does not follow the registration order
    }

    [Fact]
    public void The_index_is_left_out_when_it_alone_would_take_the_document_over_the_content_limit()
    {
        var doc = new JsonObject { ["format"] = 1, ["items"] = new JsonObject { ["0x1"] = new JsonObject { ["@name"] = new string('x', 900) } } }.ToJsonString();
        var index = Index(Enumerable.Range(1, 40).Select(i => Def("Item_" + i, "shaper", "Weapon_Sword", id: (uint)i)))!;
        var size = System.Text.Encoding.UTF8.GetByteCount(doc);
        var with = ContentSync.WithIndexInRoom(doc, (JsonObject)index.DeepClone(), 1 << 20, out var left);
        Assert.False(left);
        Assert.NotNull(JsonNode.Parse(with)![ItemIndex.Key]);        // room: the index goes with the document
        var tight = ContentSync.WithIndexInRoom(doc, (JsonObject)index.DeepClone(), size + 100, out left);
        Assert.True(left);                                           // the document fits alone, so it goes alone (as before null-item)
        Assert.Equal(doc, tight);
        var over = ContentSync.WithIndexInRoom(doc, (JsonObject)index.DeepClone(), size - 1, out left);
        Assert.False(left);                                          // over without the index too: BuildExport says so, as it did
        Assert.Equal(doc, over);
        Assert.Equal(doc, ContentSync.WithIndexInRoom(doc, null, 1 << 20, out left));  // no index: the document as it is
        Assert.False(left);
    }
}
