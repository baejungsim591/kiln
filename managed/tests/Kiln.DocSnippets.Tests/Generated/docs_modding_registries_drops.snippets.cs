// Made by tools/docs-site/snippets.py from docs/kiln/modding/registries/drops.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_modding_registries_drops_1
{
    [RegistryEntryPoints(RegistryEntryPoint.GameStart | RegistryEntryPoint.WorldLoad)]
    public sealed partial class Snippet : Mod
    {
        public override void OnRegistry(RegistryContext context)
        {
            if (!Kiln.Registry.Registries.Available) return;
            var registry = Kiln.Registry.Registries.For(context);
#line 66 "docs/kiln/modding/registries/drops.md"
registry.Alter(stage =>
{
    var table = stage.Drops["game:lootcontainer_enemy_skeleton_elite"];
    foreach (var entry in table.Entries) entry.Chance = entry.Chance * 0.5;
    table.Entries[0].Count.Max = 5;                      // one stack's most
    var bonus = table.Entries.AppendNew();               // a new stack: what you set on it goes into the append
    bonus.Item = new RegistryId("game:material_t1_wood_logs");
    bonus.Count.Min = 1; bonus.Count.Max = 3; bonus.Chance = 0.25;
});
#line default
        }
    }
}

namespace DocSnippets.docs_modding_registries_drops_2
{
    [RegistryEntryPoints(RegistryEntryPoint.GameStart)]
    public sealed partial class Snippet : Mod
    {
        public override void OnRegistry(RegistryContext context)
        {
            if (!Kiln.Registry.Registries.Available) return;
            var registry = Kiln.Registry.Registries.For(context);
#line 90 "docs/kiln/modding/registries/drops.md"
if (Capabilities.Is("registry.drops.add"))  // adding a table has its own row (GameStart only)
    registry.Add(stage =>
    {
        // a copy of the gentian harvest's table (Food_T5_raw_herb_Gentian x2..3)
        stage.Drops.AddLike(new("nightcrops:lily_harvest"), new("game:scatter_loot_coldheights_yellow_gentian_c_01_harvest"), table =>
        {
            table.Entries[0].Chance = 0;                     // the copied gentian stack: never (a stack's item cannot change)
            var lily = table.Entries.AppendNew();            // the mod's harvest
            lily.Item = new RegistryId("nightcrops:midnight_lily");
            lily.Count.Min = 2; lily.Count.Max = 3; lily.Chance = 1;
        });
    });
#line default
        }
    }
}
