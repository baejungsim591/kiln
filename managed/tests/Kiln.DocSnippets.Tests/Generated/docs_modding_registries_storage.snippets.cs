// Made by tools/docs-site/snippets.py from docs/kiln/modding/registries/storage.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_modding_registries_storage_1
{
#line 110 "docs/kiln/modding/registries/storage.md"
[RegistryEntryPoints(RegistryEntryPoint.GameStart)]
public sealed class ChestStock : Mod
{
    public override void OnRegistry(RegistryContext context)
    {
        if (!Kiln.Registry.Registries.Available) return;    // kiln.registry: the host's registry transport
        Kiln.Registry.Registries.For(context).Alter(stage =>
        {
            var chest = stage.Storage["game:prop_decoration_t1_storage_24"];
            chest.CraftingStock = true;                         // GameStart: in the templates (WorldLoad: Kiln's list)
            if (chest.CraftingStock) chest.AreaDeposit = true;  // a container without crafting stock has no switch
        });
    }
}
#line default
}

namespace DocSnippets.docs_modding_registries_storage_2
{
#line 130 "docs/kiln/modding/registries/storage.md"
[RegistryEntryPoints(RegistryEntryPoint.GameStart)]
public sealed class SilverChestTwo : Mod
{
    public override void OnRegistry(RegistryContext context)
    {
        if (!Kiln.Registry.Registries.Available) return;
        Kiln.Registry.Registries.For(context).Alter(stage =>
        {
            var chest = stage.Storage["game:lootchest_random_silver_nomultiplayerscaling"];
            chest.Loot.Slots.Min = 2;   // both numbers: a minimum above the maximum or the slot count gives nothing
            chest.Loot.Slots.Max = 2;
        });
    }
}
#line default
}
