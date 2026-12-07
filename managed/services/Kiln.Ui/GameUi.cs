// SPDX-License-Identifier: MIT
// The game's own UI (Forge: ScreenEvent / GuiScreenEvent.InitGuiEvent to add buttons, the current Screen):
// which game screen is open (Ui.Screens), entries in the game's main menu and pause menu (Ui.Menus), and texts in the
// game's language (UiText). Native side: kiln.ui's game.cpp (docs/re/game-ui.md). Usage: docs/kiln/ui.md.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;

namespace Kiln;

/// <summary>A text in several languages: Kiln shows the one for the game's text language (exact key like "pt-br", then
/// the primary language "pt", then "en", then "*"). A plain string converts to a text for every language.</summary>
public sealed class UiText
{
    private readonly Dictionary<string, string> _texts;

    /// <summary>A text that is the same in every language.</summary>
    public UiText(string text) => _texts = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase) { ["*"] = text ?? "" };

    /// <summary>A text per language: the keys are language keys ("en", "pt-br") or <c>*</c> for any language.</summary>
    public UiText(IReadOnlyDictionary<string, string> texts)
    {
        _texts = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        foreach (var (k, v) in texts) _texts[Key(k)] = v ?? "";
        if (_texts.Count == 0) _texts["*"] = "";
    }

    /// <summary><c>UiText.Of(("en", "Mods"), ("de", "Mods"), ("fr", "Mods"))</c>.</summary>
    public static UiText Of(params (string Language, string Text)[] texts) =>
        new(texts.ToDictionary(t => t.Language, t => t.Text, StringComparer.OrdinalIgnoreCase));

    /// <summary>A plain string as a text for every language.</summary>
    public static implicit operator UiText(string text) => new(text);

    /// <summary>The languages given ("en", "de", "*", ...).</summary>
    public IReadOnlyCollection<string> Languages => _texts.Keys;

    /// <summary>The text for a game language key ("de-de", "en-us"; see <see cref="GameLanguage"/>).</summary>
    public string For(string languageKey)
    {
        var k = Key(languageKey);
        if (k.Length > 0)
        {
            if (_texts.TryGetValue(k, out var t)) return t;
            var dash = k.IndexOf('-');
            if (dash > 0 && _texts.TryGetValue(k[..dash], out t)) return t;
        }
        if (_texts.TryGetValue("en", out var en)) return en;
        if (_texts.TryGetValue("en-us", out en)) return en;
        if (_texts.TryGetValue("*", out var all)) return all;
        return _texts.Values.First();
    }

    /// <summary>The text in the game's current language.</summary>
    public override string ToString() => For(GameLanguage.Current);

    /// <summary>As JSON {"en": "...", ...} (what kiln.craftmenu takes).</summary>
    internal string ToJson() => System.Text.Json.JsonSerializer.Serialize(_texts);

    private static string Key(string k) => (k ?? "").Trim().Replace('_', '-').ToLowerInvariant();
}

/// <summary>The game's text language (keen::LanguageId, from the game's reflection; docs/re/content.md 8.1).</summary>
public static class GameLanguage
{
    private static readonly string[] Keys =
    [
        "", "en-us", "en-gb", "de-de", "nl-nl", "fr-fr", "it-it", "es-es", "es-mx", "ru-ru", "pl-pl", "ja-jp", "id-id",
        "ko-kr", "ms-my", "pt-pt", "pt-br", "th-th", "tr-tr", "vi-vn", "zh-cn", "zh-tw", "fr-ca", "es-419", "bg-bg",
        "cs-cz", "da-dk", "fi-fi", "el-gr", "hu-hu", "no-no", "nb-no", "ro-ro", "sv-se", "uk-ua",
    ];

    /// <summary>"de-de", "en-us", ...; "en-us" when unknown (dedicated server, the game's source strings, an older build).</summary>
    public static string Current => KeyOf(Ui.Screens.Current.LanguageId);

    /// <summary>The key of a keen::LanguageId value.</summary>
    public static string KeyOf(uint languageId) => languageId > 0 && languageId < Keys.Length ? Keys[languageId] : "en-us";
}

/// <summary>keen::UiState: the game's top-level UI state.</summary>
public enum GameUiState : byte
{
    /// <summary>No state yet (boot), or a dedicated server.</summary>
    None = 0,
    /// <summary>Start-up logos and the title screen.</summary>
    Preload = 1,
    /// <summary>The main menu (landing page, character and world selection, the main menu's settings).</summary>
    PreGame = 2,
    /// <summary>Loading a world.</summary>
    Load = 3,
    /// <summary>The lore intro.</summary>
    LoreIntro = 4,
    /// <summary>The lore outro.</summary>
    LoreOutro = 5,
    /// <summary>The credits.</summary>
    Credits = 6,
    /// <summary>In game: <see cref="GameScreen.Hud"/> says which screen is open.</summary>
    Play = 7,
}

/// <summary>keen::HudScreenType (reflected enum of client 26404966): the screen open in game.</summary>
/// <remarks>The names follow the game; numbers are stable Kiln ids, mapped by reflected name since 0.2.0-dev.32.15. Kiln reads the screens named in <see cref="ScreenKind"/> and <see cref="GameScreen.Target"/>; for the others the description here only says what the name says.</remarks>
// kiln-game-value: not a game value: stable Kiln screen ids; HudScreenNames maps all native reads by reflected name
public enum HudScreen : byte
{
    /// <summary>Not a screen: the game's invalid value. <see cref="ScreenKind"/> treats it as in game.</summary>
    Invalid = 0,
    /// <summary>Playing with no menu open: the HUD.</summary>
    InGame = 1,
    /// <summary>The pause (system) menu, opened with Escape.</summary>
    SystemMenu = 2,
    /// <summary>The settings menu.</summary>
    SettingsMenu = 3,
    /// <summary>The tabbed in-game menu (character, map, journal, crafting, backpack, skills).</summary>
    InGameMenu = 4,
    /// <summary>The map.</summary>
    Map = 5,
    /// <summary>The journal.</summary>
    Journal = 6,
    /// <summary>The character screen.</summary>
    Character = 7,
    /// <summary>The player's own crafting menu.</summary>
    PlayerCrafting = 8,
    /// <summary>The backpack.</summary>
    Backpack = 9,
    /// <summary>The skill tree.</summary>
    SkillTree = 10,
    /// <summary>The skill tree's respec screen.</summary>
    SkillTreeRespec = 11,
    /// <summary>The flame altar's screen.</summary>
    FlameAltar = 12,
    /// <summary>The altar upgrade screen.</summary>
    AltarUpgrade = 13,
    /// <summary>The flame upgrade screen.</summary>
    FlameUpgrade = 14,
    /// <summary>The altar deactivate screen.</summary>
    AltarDeactivate = 15,
    /// <summary>The altar re-skill screen.</summary>
    AltarReskill = 16,
    /// <summary>The altar's item pickup screen.</summary>
    AltarItemPickup = 17,
    /// <summary>The lore reading screen.</summary>
    LoreReading = 18,
    /// <summary>The signpost screen.</summary>
    Signpost = 19,
    /// <summary>The logic editor screen.</summary>
    LogicEditor = 20,
    /// <summary>A read-only loot chest's screen.</summary>
    ReadOnlyLootChest = 21,
    /// <summary>A storage chest's screen, a chest-style transfer screen. <see cref="GameScreen.Target"/> is the chest.</summary>
    StorageChest = 22,
    /// <summary>The collection screen.</summary>
    Collection = 23,
    /// <summary>The feeding station's screen.</summary>
    FeedingStation = 24,
    /// <summary>A crafting station's crafting menu (see <see cref="CraftingScreen"/>).</summary>
    StationBasedCrafting = 25,
    /// <summary>An NPC's dialog.</summary>
    NpcDialog = 26,
    /// <summary>An NPC's crafting menu.</summary>
    NpcCrafting = 27,
    /// <summary>A production station's screen (a kiln, smelter, loom, seed bed). The game draws it as a transfer screen: see <see cref="CraftingScreen.IsFactory"/>. <see cref="GameScreen.Target"/> is the station.</summary>
    FactoryCrafting = 28,
    /// <summary>The blueprint multi tool's screen.</summary>
    BlueprintMultiTool = 29,
    /// <summary>The blueprint multi tool's material catalog.</summary>
    BlueprintMultiToolMaterialCatalog = 30,
    /// <summary>The overgrowth multi tool's screen.</summary>
    OvergrowthMultiTool = 31,
    /// <summary>The decay multi tool's screen.</summary>
    DecayMultiTool = 32,
    /// <summary>The screwdriver multi tool's building mode screen.</summary>
    ScrewdriverMultiToolBuildingMode = 33,
    /// <summary>The screwdriver multi tool's graph manager screen.</summary>
    ScrewdriverMultiToolGraphManager = 34,
    /// <summary>The screwdriver multi tool's entity configuration screen.</summary>
    ScrewdriverMultiToolEntityConfig = 35,
    /// <summary>The terraforming side menu.</summary>
    TerraformingSideMenu = 36,
    /// <summary>The NPC summoner menu.</summary>
    NpcSummonerMenu = 37,
    /// <summary>The user feedback screen.</summary>
    UserFeedback = 38,
    /// <summary>The Twitch drops screen.</summary>
    TwitchDrops = 39,
    /// <summary>The screen to redeem commerce products.</summary>
    RedeemCommerceProducts = 40,
    /// <summary>A commerce product chest's screen, a chest-style transfer screen. <see cref="GameScreen.Target"/> is the chest.</summary>
    CommerceProductChest = 41,
    /// <summary>The item tinting screen.</summary>
    ItemTinting = 42,
    /// <summary>The text chat.</summary>
    TextChat = 43,
    /// <summary>The social screen.</summary>
    Social = 44,
    /// <summary>The Shroud Forge screen (the Gem Forge).</summary>
    ShroudForge = 45,
    /// <summary>The character customization screen.</summary>
    CharacterCustomization = 46,
    /// <summary>The rename screen.</summary>
    Rename = 47,
    /// <summary>The take-screenshot screen.</summary>
    TakeScreenshot = 48,
    /// <summary>An info popup.</summary>
    InfoPopup = 49,
    /// <summary>The new commerce unlock screen.</summary>
    NewCommerceUnlock = 50,
    /// <summary>No UI is drawn. <see cref="ScreenKind"/> treats it as in game.</summary>
    NoUi = 51,
    /// <summary>The game's tech gallery screen.</summary>
    TechGallery = 52,
    /// <summary>The game's YcPlayground screen.</summary>
    YcPlayground = 53,
}

/// <summary>What kind of screen the player looks at (a summary of <see cref="GameUiState"/> and <see cref="HudScreen"/>).</summary>
public enum ScreenKind
{
    /// <summary>No game UI yet (boot), or a dedicated server.</summary>
    None,
    /// <summary>Start-up logos and the title screen.</summary>
    Title,
    /// <summary>The main menu (landing page, character and world selection, the main menu's settings).</summary>
    MainMenu,
    /// <summary>Loading a world.</summary>
    Loading,
    /// <summary>The lore intro / outro.</summary>
    Cinematic,
    /// <summary>The credits.</summary>
    Credits,
    /// <summary>Playing: the HUD, no menu open.</summary>
    InGame,
    /// <summary>The pause (system) menu, opened with Escape.</summary>
    PauseMenu,
    /// <summary>The settings menu.</summary>
    Settings,
    /// <summary>The tabbed in-game menu (character, map, journal, crafting, backpack, skills) or the backpack.</summary>
    Inventory,
    /// <summary>The map.</summary>
    Map,
    /// <summary>The journal.</summary>
    Journal,
    /// <summary>The character screen (or character customization).</summary>
    Character,
    /// <summary>A crafting menu: the player's own, a crafting station's, an NPC's or a factory's (see <see cref="GameScreen.Crafting"/>).</summary>
    Crafting,
    /// <summary>The skill tree (or its respec screen).</summary>
    SkillTree,
    /// <summary>A storage or loot chest.</summary>
    Storage,
    /// <summary>NPC dialog.</summary>
    Dialog,
    /// <summary>The text chat.</summary>
    Chat,
    /// <summary>Any other game screen (see <see cref="GameScreen.Hud"/>).</summary>
    Other,
}

/// <summary>A crafting menu that is open, or (since 0.2.0-dev.29.15) a production station's screen (<see cref="IsFactory"/>).</summary>
/// <param name="AtStation">A crafting station's menu (workbench, forge, an NPC's, a kiln's...); false for the player's own.</param>
/// <param name="Workshop">keen::WorkshopId of the menu (the station's kind, e.g. the Workbench 0x4da88f73; 0 = the
/// player's own crafting). Pass it to <c>Ui.Crafting.AddTab</c> / <c>AddSubcategory</c>. On a factory screen: the workshop the
/// game keeps for the station in use (play data +0x2e48), which its crafting code reads as the station's; that it is the
/// factory's own was not seen in a game: check it (0 or another station's is possible).</param>
/// <param name="Recipe">The recipe id selected in the menu, 0 = none (always 0 on a factory screen).</param>
/// <param name="Journal">The journal's recipe book.</param>
public readonly record struct CraftingScreen(bool AtStation, uint Workshop, uint Recipe, bool Journal)
{
    /// <summary>A production station's screen (keen::HudScreenType FactoryCrafting: a kiln, smelter, loom, seed bed...): the game
    /// draws it as a transfer screen, not with its crafting menu, so Kiln's tabs and subcategories never show there;
    /// <c>Ui.Crafting.AddPanel</c> panels do when their options set <c>AtFactories</c>. Since 0.2.0-dev.29.15.</summary>
    public bool IsFactory { get; init; }

    /// <summary>On a factory screen, the station's entity: the entity the game's screen is about (play data +0x2c50). Entities
    /// the game replicates have the server's ids, so a mod's server half can find the station by it (check that the player is
    /// near it before acting). <see cref="EntityId.None"/> elsewhere and on a build where Kiln does not read it. Since
    /// 0.2.0-dev.29.15.</summary>
    public EntityId Station { get; init; }
}

/// <summary>The game screen of the last UI frame. <c>StationWorkshop</c>: the workshop id of the crafting station the
/// player uses (0 when none).</summary>
/// <param name="State">The game's top-level UI state.</param>
/// <param name="Hud">The screen open in game: meaningful while <paramref name="State"/> is <see cref="GameUiState.Play"/>, otherwise <see cref="HudScreen.Invalid"/>.</param>
/// <param name="Kind">A summary of <paramref name="State"/> and <paramref name="Hud"/>.</param>
/// <param name="StationWorkshop">The game's <c>keen::WorkshopId</c> of the crafting station the player uses; 0 when none.</param>
/// <param name="Crafting">The crafting menu that is open (or a production station's screen); null when none is.</param>
/// <param name="LanguageId">The game's <c>keen::LanguageId</c> of its text language; 0 when unknown. <see cref="Language"/> is its key.</param>
/// <param name="Frame">Game UI frames since start, at the frame this was read.</param>
public readonly record struct GameScreen(GameUiState State, HudScreen Hud, ScreenKind Kind, uint StationWorkshop,
    CraftingScreen? Crafting, uint LanguageId, ulong Frame)
{
    /// <summary>No screen known: no UI state, no HUD screen, no crafting menu.</summary>
    public static readonly GameScreen None = new(GameUiState.None, HudScreen.Invalid, ScreenKind.None, 0, null, 0, 0);

    /// <summary>The entity the open screen is about, on the screens the game draws as a chest-style transfer screen: a storage
    /// chest's (<see cref="HudScreen.StorageChest"/>, <see cref="HudScreen.CommerceProductChest"/>) and a production
    /// station's (<see cref="HudScreen.FactoryCrafting"/>, also <see cref="CraftingScreen.Station"/>). Entities the game
    /// replicates have the server's ids: send it to your server half, which checks the player may use it and is near it
    /// before acting. <see cref="EntityId.None"/> on other screens, on a build where Kiln does not read it, and for the frame or
    /// two before the game names it (a later change of it is a screen change: <see cref="Ui.Screens.Changed"/>). Since
    /// 0.2.0-dev.30.</summary>
    public EntityId Target { get; init; }

    /// <summary>One of the game's own popups is open over its UI: the item menu a right-click on an inventory slot opens
    /// (Equip, Salvage, Delete), a drop-down, a context menu, or the game's error popup. Kiln's overlay draws above the
    /// game's UI, so a mod drawing over the game's screens can step aside while it is true (Ui.Inventory's marks already
    /// do). As of the UI frame this screen is of: false on a screen read longer ago, and on a game build where Kiln does not
    /// read the popups (capability <c>ui.popups</c> off). Opening or closing a popup is not a screen change
    /// (<see cref="Ui.Screens.Changed"/> does not fire): read it from <see cref="Ui.Screens.Current"/>, on
    /// <see cref="Ui.Screens.UiTick"/> or in a draw callback. Read from the game's code, not yet seen in a running game.
    /// Since 0.2.0-dev.31.9 (GitHub issue 117).</summary>
    public bool PopupOpen { get; init; }

    /// <summary>Is a popup open in the UI frame <paramref name="frame"/> (kiln.ui's popups, read now)? The popups of that
    /// frame or of the one after it (a frame may end between the two reads); anything older or unknown: false.</summary>
    internal static bool PopupOpenAt(ulong frame, UiNative.Popups? popups) =>
        popups is { } p && p.Flags != 0 && frame != 0 && (p.Frame == frame || p.Frame == frame + 1);

    /// <summary>The HUD screens whose <see cref="Target"/> Kiln reads (the chest-style transfer screen's three modes).</summary>
    internal static bool TargetScreen(HudScreen h) => h is HudScreen.StorageChest or HudScreen.CommerceProductChest or HudScreen.FactoryCrafting;

    /// <summary>The game's text language key ("de-de", ...).</summary>
    public string Language => GameLanguage.KeyOf(LanguageId);

    /// <summary>True on the main menu (<see cref="ScreenKind.MainMenu"/>).</summary>
    public bool IsMainMenu => Kind == ScreenKind.MainMenu;
    /// <summary>True in the pause menu (<see cref="ScreenKind.PauseMenu"/>).</summary>
    public bool IsPaused => Kind == ScreenKind.PauseMenu;
    /// <summary>True while a world is played: <see cref="State"/> is <see cref="GameUiState.Play"/>, whatever screen is open.</summary>
    public bool InGame => State == GameUiState.Play;

    /// <summary>True when one of the game's menus covers the world, so the play HUD is not shown: the map, the inventory, a
    /// crafting menu, a chest, the character screen, the journal, the skill tree, an NPC dialog, the pause and settings menus,
    /// and the title, main menu, loading, cinematic and credits screens. False on the HUD, in the text chat and on a screen
    /// Kiln does not name (<see cref="ScreenKind.Other"/>, <see cref="ScreenKind.None"/>). The rule
    /// <see cref="RenderFrameEvent.World"/>, <see cref="RenderFrameEvent.PlayHud"/> and <see cref="HudLine.PlayHudOnly"/> follow:
    /// test it in your own windows or <c>Ui.Frame</c> handlers to show them only while playing. Since 0.2.0-dev.32.2.</summary>
    public bool CoversWorld => WorldDraw.HiddenOn(Kind);

    internal static ScreenKind KindOf(GameUiState s, HudScreen h, byte crafting) => s switch
    {
        GameUiState.None => ScreenKind.None,
        GameUiState.Preload => ScreenKind.Title,
        GameUiState.PreGame => ScreenKind.MainMenu,
        GameUiState.Load => ScreenKind.Loading,
        GameUiState.LoreIntro or GameUiState.LoreOutro => ScreenKind.Cinematic,
        GameUiState.Credits => ScreenKind.Credits,
        _ when crafting != 0 && h is HudScreen.InGameMenu or HudScreen.Journal => ScreenKind.Crafting,
        _ => h switch
        {
            HudScreen.InGame or HudScreen.NoUi or HudScreen.Invalid => ScreenKind.InGame,
            HudScreen.SystemMenu => ScreenKind.PauseMenu,
            HudScreen.SettingsMenu => ScreenKind.Settings,
            HudScreen.InGameMenu or HudScreen.Backpack => ScreenKind.Inventory,
            HudScreen.Map => ScreenKind.Map,
            HudScreen.Journal => ScreenKind.Journal,
            HudScreen.Character or HudScreen.CharacterCustomization => ScreenKind.Character,
            HudScreen.PlayerCrafting or HudScreen.StationBasedCrafting or HudScreen.NpcCrafting or HudScreen.FactoryCrafting =>
                ScreenKind.Crafting,
            HudScreen.SkillTree or HudScreen.SkillTreeRespec => ScreenKind.SkillTree,
            HudScreen.StorageChest or HudScreen.ReadOnlyLootChest or HudScreen.CommerceProductChest => ScreenKind.Storage,
            HudScreen.NpcDialog => ScreenKind.Dialog,
            HudScreen.TextChat => ScreenKind.Chat,
            _ => ScreenKind.Other,
        },
    };

    /// <summary>A production station's screen (HUD FactoryCrafting) as a crafting screen: no crafting builder runs there, so
    /// the native screen names no crafting menu (docs/re/game-ui.md section 5).</summary>
    internal static CraftingScreen? FactoryScreen(GameUiState state, HudScreen hud, uint workshop, uint station) =>
        state == GameUiState.Play && hud == HudScreen.FactoryCrafting
            ? new CraftingScreen(true, workshop, 0, false) { IsFactory = true, Station = station != 0 ? new EntityId(station) : EntityId.None }
            : null;

    internal static GameScreen From(in UiNative.Screen s)
    {
        var state = (GameUiState)s.UiState;
        var hud = HudScreen.Invalid;
        if (state == GameUiState.Play && !HudScreenNames.TryFrom(s.HudScreen, out hud, out var why))
        {
            HudScreenNames.Warn(why);
            return None;
        }
        var target = state == GameUiState.Play && TargetScreen(hud) ? UiNative.ScreenTarget() : 0u;
        CraftingScreen? c = s.Crafting != 0 ? new CraftingScreen(s.Station != 0, s.Workshop != 0 ? s.Workshop : s.Station, s.Recipe, s.Crafting == 2)
            : hud == HudScreen.FactoryCrafting ? FactoryScreen(state, hud, s.Interaction, target) : null;
        return new GameScreen(state, hud, KindOf(state, hud, s.Crafting), s.Interaction, c, s.Language, s.Frame)
        {
            Target = target != 0 ? new EntityId(target) : EntityId.None,
            PopupOpen = PopupOpenAt(s.Frame, UiNative.ReadPopups()),
        };
    }
}

/// <summary>Posted on Kiln's event bus when the game screen changes (Forge: ScreenEvent.Opening / Closing). Tick thread,
/// at the next step after the UI frame that changed it (with the client's mods loaded in the main menu, the main menu's
/// UI tick also delivers it). Observes only: the game's own screen change has already happened. For the same change
/// without delay, on the game's UI thread, use <see cref="Ui.Screens.Changed"/>.</summary>
public sealed class ScreenChangedEvent(GameScreen previous, GameScreen current) : KilnEvent
{
    /// <summary>The screen before the change.</summary>
    public GameScreen Previous { get; } = previous;
    /// <summary>The screen after the change.</summary>
    public GameScreen Current { get; } = current;
    /// <summary>The kind opened (<see cref="Current"/>.Kind) when it differs from the previous one.</summary>
    public bool KindChanged => Previous.Kind != Current.Kind;
}

public static unsafe partial class Ui
{
/// <summary>The game's screens (client): <c>Ui.Screens.Current</c>, <c>Ui.Screens.Changed</c>.</summary>
[ClientOnly]
public static class Screens
{
    private static StrongBox<GameScreen> _current = new(GameScreen.None);  // replaced whole: readers never see a torn value
    private static ulong _screenHandle, _tickHandle;
    private static readonly OwnedList<Action<GameScreen, GameScreen>> Handlers = new();
    private static readonly OwnedList<Action<GameScreen>> TickHandlers = new();

    /// <summary>The screen kiln.ui reads from the game's UI (any thread). <see cref="GameScreen.None"/> when not available.</summary>
    [AnyThread]
    public static GameScreen Current
    {
        get
        {
            if (!UiNative.HasGameUi) return Volatile.Read(ref _current).Value;
            UiNative.Screen s = default;
            s.Size = (uint)sizeof(UiNative.Screen);
            return UiNative.T->GetScreen(&s) == UiNative.Ok ? GameScreen.From(s) : GameScreen.None;
        }
    }

    /// <summary>The screen read now, once for a render frame (RenderFrameEvent): false, <see cref="GameScreen.None"/>, when it is
    /// not known (no game-UI integration on this build, or kiln.ui could not read it).</summary>
    internal static bool TryRead(out GameScreen screen)
    {
        screen = GameScreen.None;
        if (!UiNative.HasGameUi) return false;
        UiNative.Screen s = default;
        s.Size = (uint)sizeof(UiNative.Screen);
        if (UiNative.T->GetScreen(&s) != UiNative.Ok) return false;
        screen = GameScreen.From(s);
        return screen != GameScreen.None;
    }

    /// <summary>The game-UI integration runs on this build (feature ui.screens).</summary>
    public static bool Available
    {
        get
        {
            if (!UiNative.HasGameUi) return false;
            UiNative.Screen s = default;
            s.Size = (uint)sizeof(UiNative.Screen);
            return UiNative.T->GetScreen(&s) == UiNative.Ok;
        }
    }

    /// <summary>(previous, current) on the game's UI thread right after the UI frame in which the screen changed, in
    /// the main menu too. Runs as the subscribing mod; keep it short. Owned by the calling mod.</summary>
    public static event Action<GameScreen, GameScreen>? Changed
    {
        add
        {
            UiEngine.EnsureStarted();
            Handlers.Add(value);
        }
        remove => Handlers.Remove(value);
    }

    /// <summary>Every game UI frame on the game's UI thread (menus included). Owned by the calling mod.</summary>
    public static event Action<GameScreen>? UiTick
    {
        add
        {
            UiEngine.EnsureStarted();
            TickHandlers.Add(value);
            EnsureTick();
        }
        remove => TickHandlers.Remove(value);
    }

    internal static void Start()
    {
        if (!UiNative.HasGameUi || _screenHandle != 0) return;
        ulong h = 0;
        if (UiNative.T->SubscribeScreen(0, &OnScreen, null, &h) != UiNative.Ok) return;
        UiNative.Screen s = default;
        s.Size = (uint)sizeof(UiNative.Screen);
        if (UiNative.T->GetScreen(&s) == UiNative.Ok) Volatile.Write(ref _current, new StrongBox<GameScreen>(GameScreen.From(s)));
        Volatile.Write(ref _screenHandle, h);
        var c0 = _current.Value;
        UiEngine.Log(LogLevel.Info, $"game screens: {c0.Kind} ({c0.State}/{c0.Hud})");
    }

    /// <summary>Kiln's own users of the UI tick (Ui.GameHints): kiln.ui's tick subscription without a mod handler.</summary>
    internal static void EnsureTickInternal()
    {
        UiEngine.EnsureStarted();
        EnsureTick();
    }

    private static void EnsureTick()
    {
        if (!UiNative.HasGameUi || _tickHandle != 0) return;
        ulong h = 0;
        if (UiNative.T->SubscribeUiTick(0, &OnTick, null, &h) == UiNative.Ok) _tickHandle = h;
    }

    internal static void RemoveOwnedBy(ModContext mod)
    {
        Handlers.RemoveOwnedBy(mod);
        TickHandlers.RemoveOwnedBy(mod);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnScreen(UiNative.Screen* now, UiNative.Screen* before, void* user)
    {
        try
        {
            var prev = Volatile.Read(ref _current).Value;
            var cur = GameScreen.From(*now);
            Volatile.Write(ref _current, new StrongBox<GameScreen>(cur));
            if (prev.LanguageId != cur.LanguageId)
            {
                Menus.LanguageChanged();
                UiEntityNav.LanguageChanged(GameLanguage.KeyOf(cur.LanguageId));  // navigation sessions' labels follow
                KilnText.Refresh(GameLanguage.KeyOf(cur.LanguageId));  // Kiln's own texts follow (setting auto), drawing off too
            }
            if (prev.Kind != cur.Kind) UiEngine.Log(LogLevel.Debug, $"game screen {prev.Kind} -> {cur.Kind} ({cur.State}/{cur.Hud})");
            Crafting.ScreenChanged(prev, cur);
            UiInventoryScreens.ScreenChanged(cur);
            RefusalNotice.ScreenChanged(prev, cur);
            ModStartNotice.ScreenChanged(prev, cur);  // the first main menu: one toast when mods did not start
            ModChangelogNotice.ScreenChanged(prev, cur);  // the first main menu: "What's new" for mods that updated
            SfiSafetyNotice.ScreenChanged(prev, cur);  // entering a world shows the do-not-save banner again
            try { ToolInput.ScreenChanged(cur); }  // a game screen over play ends the tool input session (0.2.0-dev.32.16)
            catch (Exception e) { UiEngine.Log(LogLevel.Error, $"tool input: {e}"); }
            foreach (var (h, owner) in Handlers.Snapshot()) UiModCalls.Invoke(owner, x => h(x.prev, x.cur), (prev, cur), "Ui.Screens.Changed");
            if (Events.HasSubscribers<ScreenChangedEvent>()) Events.Enqueue(new ScreenChangedEvent(prev, cur));
        }
        catch (Exception e)
        {
            UiEngine.Log(LogLevel.Error, $"screen: {e}");
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnTick(UiNative.Screen* now, void* user)
    {
        try
        {
            var cur = GameScreen.From(*now);
            try { GameHintsRuntime.Tick(cur); }  // Ui.GameHints: what the game's key-hint bar shows from the next frame on
            catch (Exception e) { UiEngine.Log(LogLevel.Error, $"game hints: {e}"); }
            try { GameScreenRowsRuntime.Tick(cur); }  // Ui.GameScreenRows: presses, then the rows on the game's screen
            catch (Exception e) { UiEngine.Log(LogLevel.Error, $"game screen rows: {e}"); }
            foreach (var (h, owner) in TickHandlers.Snapshot()) UiModCalls.Invoke(owner, h, cur, "Ui.Screens.UiTick");
        }
        catch (Exception e)
        {
            UiEngine.Log(LogLevel.Error, $"ui tick: {e}");
        }
    }
}
}

/// <summary>Where an entry goes.</summary>
public enum MenuLocation
{
    /// <summary>The main menu's entry list (next to Play, Settings, Quit).</summary>
    MainMenu = 1,
    /// <summary>The pause (system) menu opened with Escape in game.</summary>
    PauseMenu = 2,
}

/// <summary>An entry in one of the game's menus, drawn by the game's own entry renderer (its look and sounds, mouse,
/// keyboard and gamepad navigation), right above the menu's Settings entry.</summary>
public sealed class MenuEntry : IDisposable
{
    internal ulong Handle;
    private UiText _text;
    private bool _visible = true, _attention;

    internal MenuEntry(MenuLocation where, UiText text, Action onClick, int order, ModContext? owner)
    {
        Location = where;
        _text = text;
        OnClick = onClick;
        Order = order;
        Owner = owner;
    }

    /// <summary>The menu the entry is in.</summary>
    public MenuLocation Location { get; }
    /// <summary>Where the entry sits: lower first (see <see cref="Ui.Menus.Add"/>).</summary>
    public int Order { get; }
    internal ModContext? Owner { get; }

    /// <summary>Runs on the game's UI thread after the frame in which the player chose the entry, as the owning mod.</summary>
    public Action OnClick { get; set; }

    /// <summary>The label (any thread; per language).</summary>
    [AnyThread]
    public UiText Text
    {
        get => _text;
        set
        {
            _text = value;
            Ui.Menus.Push(this);
        }
    }

    /// <summary>False hides the entry from the menu without removing it. Default true.</summary>
    public bool Visible
    {
        get => _visible;
        set
        {
            _visible = value;
            Ui.Menus.Push(this);
        }
    }

    /// <summary>The game's attention marker next to the label (pause menu only).</summary>
    public bool Attention
    {
        get => _attention;
        set
        {
            _attention = value;
            Ui.Menus.Push(this);
        }
    }

    internal uint Flags => (_visible ? 0u : 1u) | (_attention ? 2u : 0u);

    /// <summary>Takes the entry out of the menu (also done when the owning mod unloads).</summary>
    public void Dispose() => Ui.Menus.Remove(this);
}

public static unsafe partial class Ui
{
/// <summary>Entries in the game's own menus (Forge: adding buttons in ScreenEvent.Init): <c>Ui.Menus.Add</c>.</summary>
[ClientOnly]
public static class Menus
{
    private static readonly object Lock = new();
    private static readonly Dictionary<ulong, MenuEntry> Entries = new();

    /// <summary>The game-menu entries work on this build (features ui.main_menu / ui.system_menu).</summary>
    public static bool Available => Screens.Available;

    /// <summary>Adds an entry to the main menu or the pause menu. Lower <paramref name="order"/> first; Kiln's own
    /// "Mods" entry has order 1000. Owned by the calling mod. Returns null when this menu is not available (dedicated
    /// server, unsupported build). The game's menus do not scroll by themselves. By default (the player's Kiln setting
    /// <c>modEntries</c>: Auto, Few, Always, Never) the pause menu draws every entry where Kiln can make it scroll,
    /// and a menu that cannot scroll draws mods' entries only while it has at most 3 of them; an entry that is not
    /// drawn is chosen from Kiln's Mods page ("Menu entries") instead, and <c>OnClick</c> runs the same way.</summary>
    public static MenuEntry? Add(MenuLocation where, UiText text, Action onClick, int order = 0)
    {
        ArgumentNullException.ThrowIfNull(text);
        ArgumentNullException.ThrowIfNull(onClick);
        UiEngine.EnsureStarted();
        if (!UiNative.HasGameUi) return null;
        var e = new MenuEntry(where, text, onClick, order, UiModCalls.Caller);
        ulong h = 0;
        var label = text.ToString();
        var rc = UiNative.T->MenuAdd(0, (uint)where, order, Utf8.Of(label), &OnEntry, null, &h);
        if (rc != UiNative.Ok)
        {
            UiEngine.Log(LogLevel.Warn, $"menu entry '{label}' ({where}) not added: rc {rc}");
            return null;
        }
        e.Handle = h;
        lock (Lock) Entries[h] = e;
        UiModCalls.Watch(e.Owner);
        return e;
    }

    /// <summary>Adds the same entry to the main menu and the pause menu.</summary>
    public static (MenuEntry? Main, MenuEntry? Pause) AddToBoth(UiText text, Action onClick, int order = 0) =>
        (Add(MenuLocation.MainMenu, text, onClick, order), Add(MenuLocation.PauseMenu, text, onClick, order));

    /// <summary>Kiln's own "Mods" entry (both menus; opens the Kiln menu).</summary>
    public static bool KilnEntryVisible
    {
        set => SetKilnEntryFlag(1u, !value);  // KILN_UI_ENTRY_HIDDEN
    }

    private static readonly object KilnEntryLock = new();
    private static uint _kilnEntryFlags;

    /// <summary>Sets or clears one KILN_UI_ENTRY_* flag of Kiln's own entry and sends them all: menu_set replaces every
    /// flag, so hiding the entry and its attention marker keep each other. Any thread.</summary>
    internal static void SetKilnEntryFlag(uint flag, bool on)
    {
        lock (KilnEntryLock)
        {
            _kilnEntryFlags = on ? _kilnEntryFlags | flag : _kilnEntryFlags & ~flag;
            if (UiNative.HasGameUi) UiNative.T->MenuSet(0, Utf8.Of(KilnText.T("native.menu.mods")), _kilnEntryFlags);
        }
    }

    internal static void Push(MenuEntry e)
    {
        if (e.Handle == 0 || !UiNative.HasGameUi) return;
        UiNative.T->MenuSet(e.Handle, Utf8.Of(e.Text.ToString()), e.Flags);
    }

    internal static void Remove(MenuEntry e)
    {
        lock (Lock)
            if (!Entries.Remove(e.Handle)) return;
        if (UiNative.HasGameUi) UiNative.T->Unsubscribe(e.Handle);
        e.Handle = 0;
    }

    internal static void RemoveOwnedBy(ModContext mod)
    {
        MenuEntry[] mine;
        lock (Lock) mine = Entries.Values.Where(e => ReferenceEquals(e.Owner, mod)).ToArray();
        foreach (var e in mine) Remove(e);
    }

    /// <summary>The name of the mod that added the entry with this handle; "Kiln" for Kiln's own, null for an entry not
    /// added through here (a native plugin's).</summary>
    internal static string? OwnerName(ulong handle)
    {
        lock (Lock)
            return Entries.TryGetValue(handle, out var e) ? e.Owner?.Info.Name ?? "Kiln" : null;
    }

    internal static void LanguageChanged()
    {
        MenuEntry[] all;
        lock (Lock) all = Entries.Values.ToArray();
        foreach (var e in all) Push(e);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnEntry(ulong handle, void* user)
    {
        try
        {
            MenuEntry? e;
            lock (Lock) Entries.TryGetValue(handle, out e);
            if (e is null) return;
            UiModCalls.Invoke(e.Owner, static a => a(), e.OnClick, $"menu entry '{e.Text}'");
        }
        catch (Exception ex)
        {
            UiEngine.Log(LogLevel.Error, $"menu entry: {ex}");
        }
    }
}
}
