// SPDX-License-Identifier: MIT
#pragma warning disable KILNX031
using Kiln;
using Kiln.Registry;
using DataRegistry = Kiln.Registry.Registries;

namespace TestMods;

// dev.32 R3c: the storage registry's two writable fields and a skill node's amount, authored offline: an ordinary chest made
// crafting stock with area deposits, an attribute node's amount doubled (read from its seed); loot-registry: a loot chest that gives
// exactly two random items and a loot container that gives none
public sealed class TkStorageMod : Mod
{
    public override void OnRegistry(RegistryContext context)
    {
        var registry = DataRegistry.For(context);
        registry.Alter(stage =>
        {
            var chest = stage.Storage["game:prop_decoration_t1_storage_24"];
            chest.CraftingStock = true;
            chest.AreaDeposit = true;
            var node = stage.Skills["game:skill_81d8b64f"];
            node.Amount = node.Amount * 2;
            var silver = stage.Storage["game:lootchest_random_silver_nomultiplayerscaling"].Loot;
            silver.Slots.Min = 2;
            silver.Slots.Max = 2;
            stage.Storage["game:lootcontainer_corpse"].Loot.Disabled = true;
        });
    }
}
