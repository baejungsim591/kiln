// Made by tools/docs-site/snippets.py from docs/kiln/ui.md: do not edit; edit the page or
// tools/docs-site/snippets.json and run python3 -I tools/docs-site/snippets.py
#pragma warning disable CS1591

namespace DocSnippets.docs_ui_26
{
    using static DocSnippets.docs_ui_26.Stubs;
    internal static class Stubs
    {
        public static void OnWandKey(KeyPress p) { }
        public static void Resize(int by) { }
        public static void PutAway(ToolInputEnd why) { }
        public static void Warn(string? why) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 1617 "docs/kiln/ui.md"
var pad = PadInput.Read();                       // controller 0; Read(1..3) for the others
if (pad.Connected && pad.RightTrigger > 0.5f && pad.LeftStick.Y > 0) Climb.Up(pad.LeftStick);
if (pad.IsDown(PadButtons.LB | PadButtons.A)) Climb.Jump();
#line default
        }
    }
}

namespace DocSnippets.docs_ui_30
{
    using static DocSnippets.docs_ui_30.Stubs;
    internal static class Stubs
    {
        public static void BurnLetter() { }
        public static void AskInKilnsOwnWindow(string? why) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 2567 "docs/kiln/ui.md"
using var button = Ui.Inventory.AddChestButton("Count chest", screen =>
    channel.SendToServer(new CountChestRequest(screen.Container.Value)));
#line default
        }
    }
}

namespace DocSnippets.docs_ui_31
{
    using static DocSnippets.docs_ui_31.Stubs;
    internal static class Stubs
    {
        public static EntityId villager => default!;
        public static void TellPlayer(string? text) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 2589 "docs/kiln/ui.md"
using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(30));
try
{
    if (await Ui.Confirm("Burn the letter?", "It is gone for good.", "Burn", "Keep", timeout.Token))
        Client.Post(BurnLetter);
}
catch (OperationCanceledException)
{
    // no answer in 30 seconds: the question is off the screen
}
catch (KilnUnavailableException e)
{
    AskInKilnsOwnWindow(e.Reason);  // another game build, a dedicated server, ...
}
#line default
        }
    }
}

namespace DocSnippets.docs_ui_32
{
    using static DocSnippets.docs_ui_32.Stubs;
    internal static class Stubs
    {
        public static EntityId[] CraftingSurvivors() => System.Array.Empty<EntityId>();
        public static string SurvivorName(EntityId survivor) => "";
        public static void TellPlayer(string? text) { }
    }
    public sealed partial class Snippet : Mod
    {
        public async Task Run()
        {
#line 2662 "docs/kiln/ui.md"
try
{
    var result = await Ui.OpenEntityScreen(villager, EntityScreenKind.NpcCrafting);
    if (!result.Opened)
        TellPlayer(result.Reason);  // TargetGone: not in this client's world; NoWorkshop: not a crafter; ...
}
catch (KilnUnavailableException e)
{
    TellPlayer(e.Reason);  // a dedicated server, another game build, ...
}
#line default
        }
    }
}
