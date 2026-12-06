// Made by tools/docs-site/snippets.py from docs/kiln/modding/registries/README.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_modding_registries_README_1
{
#line 328 "docs/kiln/modding/registries/README.md"
[RegistryEntryPoints(RegistryEntryPoint.GameStart | RegistryEntryPoint.WorldLoad)]
public sealed class Stacks : Mod
{
    public override void OnRegistry(RegistryContext context)
    {
        if (!Kiln.Registry.Registries.Available) return;                      // kiln.registry: the host's registry transport
        var registry = Kiln.Registry.Registries.For(context);
        registry.Alter(stage => stage.Items["game:material_t1_wood_logs"].MaxStack = 500);
    }
}
#line default
}

namespace DocSnippets.docs_modding_registries_README_2
{
    [RegistryEntryPoints(RegistryEntryPoint.GameStart | RegistryEntryPoint.WorldLoad)]
    public sealed partial class Snippet : Mod
    {
        public override void OnRegistry(RegistryContext context)
        {
            if (!Kiln.Registry.Registries.Available) return;
            var registry = Kiln.Registry.Registries.For(context);
#line 436 "docs/kiln/modding/registries/README.md"
if (context.EntryPoint == RegistryEntryPoint.GameStart)
{
    if (Capabilities.Is("registry.items.add"))                                // adding and removing have their own rows
        registry.Add(stage => stage.Items.AddLike(new("my-mod:logs"), new("game:material_t1_wood_logs"),
            item => item.MaxStack = 100));
    if (Capabilities.Is("registry.loot.remove"))
        registry.Alter(stage => stage.Loot.Remove("game:material_t1_wood_logs"));
}
#line default
        }
    }
}

namespace DocSnippets.docs_modding_registries_README_3
{
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 509 "docs/kiln/modding/registries/README.md"
if (!Kiln.Registry.Registries.Available) return;                              // kiln.registry.live: the host's back-end
var change = Kiln.Registry.Registries.Change(stage =>
    stage.Items["game:material_t1_wood_logs"].MaxStack = 500);
if (!change.Result.Ok) Log.Warn(change.Result.Reason ?? "registry change not applied");
// Keep the owner-bound handle if needed. Revert recomposes the remaining layers, not an old memory snapshot.
var reverted = change.Revert();
if (!reverted.Ok) Log.Warn(reverted.Reason ?? "registry revert not applied");
#line default
        }
    }
}

namespace DocSnippets.docs_modding_registries_README_4
{
    public sealed class Settings { public int Level { get; set; } = 1; }
#line 599 "docs/kiln/modding/registries/README.md"
[RegistryEntryPoints(RegistryEntryPoint.WorldLoad)]
public sealed class Leveler : Mod
{
    public override void OnLoad() => Config.Register<Settings>().Changed += _ =>
    {
        if (!Kiln.Registry.Registries.Available) return;                      // kiln.registry.live: the host's back-end
        var again = Kiln.Registry.Registries.Reauthor();
        if (!again.Ok) Log.Warn($"not authored again: {again.Reason}");
    };
    public override void OnRegistry(RegistryContext context)
    {
        if (context.Phase != RegistryPhase.Alter || !Kiln.Registry.Registries.Available) return;
        var r = Kiln.Registry.Registries.For(context);
        var w = r.LootRules.RarityWeights;      // the values below this mod: the game's, or other mods' edits
        w.Legendary = w.Legendary * 4;          // never stacks: each pass reads below its own last edit
    }
}
#line default
}

namespace DocSnippets.docs_modding_registries_README_5
{
    public sealed partial class Snippet : Mod
    {
        public override void OnLoad()
        {
#line 945 "docs/kiln/modding/registries/README.md"
Registries.Ready += _ =>
{
    foreach (var o in Registries.Outcomes().Where(o => !o.Won))
        Log.Info(o.Refused is { } why ? $"{o.DisplayName}: not applied ({why})" : $"{o.DisplayName}: {o.Winner ?? "the game"} sets {o.Applied}");
};
#line default
        }
    }
}
