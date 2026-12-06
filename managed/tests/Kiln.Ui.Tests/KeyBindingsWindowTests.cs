// SPDX-License-Identifier: MIT
// Window keys and letter keys (KeyBindingsWindow.cs, 0.2.0-dev.32.23): a mod's window key fires only while its mod's screen
// is on top (or, with no screen, one of its interactive windows is open) and never in play; two mods' window keys on one key
// do not clash on the Keys page, a window key and a binding that fires everywhere do; the hint bar's key follows the
// player's rebinding; UiKey's letters are kiln.ui's (kiln_ui.h KILN_UI_KEY_A..Z) and never fire while a text field types.
using System.Reflection;
using System.Text.RegularExpressions;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033

namespace Kiln.KeyBindingsWindowTests;

public sealed class WindowKeyRuleTests
{
    private static ModContext Mod(string id, ulong owner) =>
        HostAccess.CreateContext(new ModInfo(id, id, "1.0.0", Path.GetTempPath()), owner, Path.GetTempPath());

    private static readonly ModContext A = Mod("a", 901), B = Mod("b", 902);

    [Fact]
    public void AWindowKeyFollowsTheTopScreenThenTheOpenWindows()
    {
        // the top screen decides: its mod's keys only, even with another mod's window open under it
        Assert.True(UiEngine.WindowKeyFires(A, [B, A], [B]));
        Assert.False(UiEngine.WindowKeyFires(B, [B, A], [B]));
        Assert.False(UiEngine.WindowKeyFires(null, [A], []));
        Assert.True(UiEngine.WindowKeyFires(null, [A, null], []));  // a Kiln screen: Kiln's own window keys
        // no screen: any open interactive window of the mod's
        Assert.True(UiEngine.WindowKeyFires(A, [], [B, A]));
        Assert.False(UiEngine.WindowKeyFires(A, [], [B]));
        Assert.False(UiEngine.WindowKeyFires(A, [], []));
    }

    [Fact]
    public void AWindowKeyNeverFiresInPlayOrUnderTheKilnMenu()
    {
        Assert.False(UiEngine.WindowKeyFires(A, captured: false));
        Assert.False(UiEngine.WindowKeyFires(null, captured: false));
    }

    private static readonly KeyChord R = KeyChord.Parse("R"), F6 = KeyChord.Parse("F6");

    private static KeyGroup Group(string name, params KeyAction[] actions) => new(name, actions);

    private static KeyAction Action(string id, KeyChord key, string? window) => new(id, id, "M", key, key, false, true, window);

    [Fact]
    public void TwoModsWindowKeysOnOneKeyClashBecauseTheirWindowsCanCoexist()
    {
        var ledger = Action("ledger.refresh", R, "ledger");
        var shop = Action("shop.restock", R, "shop");
        var clashes = KeysModel.Clashes([Group("Ledger", ledger), Group("Shop", shop)]);
        Assert.Equal([shop], KeysModel.SharedWith(ledger, clashes));
    }

    [Fact]
    public void SimultaneouslyOpenWindowsMustReportTheirSharedKey()
    {
        Assert.True(UiEngine.WindowKeyFires(A, [], [A, B]));
        Assert.True(UiEngine.WindowKeyFires(B, [], [A, B]));
        var clashes = KeysModel.Clashes([Group("A", Action("a.refresh", R, "a")), Group("B", Action("b.refresh", R, "b"))]);
        Assert.True(clashes.ContainsKey(R));
    }

    [Fact]
    public void AWindowKeyClashesWithItsOwnModsKeyAndWithAKeyThatFiresEverywhere()
    {
        var refresh = Action("ledger.refresh", R, "ledger");
        var reload = Action("ledger.reload", R, "ledger");
        var shop = Action("shop.restock", R, "shop");
        var run = Action("hands.run", R, null);
        var clashes = KeysModel.Clashes([Group("Ledger", refresh, reload), Group("Shop", shop), Group("Hands", run)]);
        Assert.Equal(["hands.run", "ledger.refresh", "ledger.reload", "shop.restock"], clashes[R].Select(a => a.Id).Order());
        // All open windows can receive owner-scoped keys simultaneously.
        Assert.Equal(["hands.run", "ledger.reload", "shop.restock"], KeysModel.SharedWith(refresh, clashes).Select(a => a.Id).Order());
        Assert.Equal(["hands.run", "ledger.refresh", "ledger.reload"], KeysModel.SharedWith(shop, clashes).Select(a => a.Id).Order());
        Assert.Equal(3, KeysModel.SharedWith(run, clashes).Count);
        // Cross-mod window clashes are reported alongside ordinary clashes.
        var f6 = KeysModel.Clashes([Group("x", Action("x.a", F6, null), Action("x.b", F6, null)), Group("y", shop, Action("ledger.r", R, "ledger"))]);
        Assert.Equal([F6, R], f6.Keys);
    }
}

[Collection(UiSerial.Name)]
public sealed class WindowKeyTests : IDisposable
{
    private const BindingFlags Static = BindingFlags.NonPublic | BindingFlags.Static;
    private readonly IKilnBackend _previous = Backend.Current;
    private readonly string _previousRoot = KilnPaths.Root;
    private readonly string _root = Path.Combine(Path.GetTempPath(), "kiln-windowkeys-" + Guid.NewGuid().ToString("N"));
    private readonly List<KeyBinding> _bindings = [];

    public WindowKeyTests()
    {
        FakeUiTable.Install();
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        Directory.CreateDirectory(Path.Combine(_root, "config"));
        KilnPaths.Root = _root;
        KilnPaths.Config = null!;
        ForgetSaved();
    }

    public void Dispose()
    {
        foreach (var b in _bindings) b.Dispose();
        ForgetSaved();
        KilnPaths.Root = _previousRoot;
        KilnPaths.Config = null!;
        Backend.Current = _previous;
        UiNative.ResetForTests();
        FakeUiTable.Free();
        try { Directory.Delete(_root, true); }
        catch (IOException) { }
    }

    private static void ForgetSaved()
    {
        typeof(KeyBindings).GetField("_loaded", Static)!.SetValue(null, false);
        typeof(KeyBindings).GetField("_saved", Static)!.SetValue(null, new Dictionary<string, string>(StringComparer.Ordinal));
    }

    private static UiNative.Key Key(uint vk, uint scan, bool down = true, bool captured = false) =>
        new() { Size = 20, Vk = vk, Scan = scan, Down = down ? (byte)1 : (byte)0, Captured = captured ? (byte)1 : (byte)0 };

    [Fact]
    public void AWindowKeyIsOnTheKeysPageAndSilentWithNoWindowOfItsMod()
    {
        var b = KeyBindings.RegisterWindowKey("test.window." + Guid.NewGuid().ToString("N"), "J", "Refresh the ledger", "Tests");
        _bindings.Add(b);
        Assert.True(b.WindowOnly);
        Assert.Equal(KeyChord.Parse("J"), b.Key);
        Assert.Contains(KeyBindings.All, x => ReferenceEquals(x, b));
        var action = KeysModel.Build([b], KeyChord.Parse("Insert"), "Kiln", "Menu").SelectMany(g => g.Actions).Single(a => a.Id == b.Id);
        Assert.Equal("kiln", action.Window);  // no mod registered it: Kiln's windows
        // in play, and with Kiln's input but no window or screen of its owner: no press
        foreach (var captured in new[] { false, true })
        {
            UiEngine.Key(Key(0x4A, 0x24, captured: captured));
            UiEngine.Key(Key(0x4A, 0x24, down: false, captured: captured));
        }
        Assert.Equal(0, b.TakePresses());
        Assert.False(new UiDraw().KeyPressed(b));
    }

    [Theory]
    [InlineData("Pad:Y")]
    [InlineData("Mouse4")]
    [InlineData("WheelUp")]
    public void AWindowKeyCannotBeReboundToAnInputItsDispatchPathDiscards(string key)
    {
        var b = KeyBindings.RegisterWindowKey("test.window." + Guid.NewGuid().ToString("N"), "R");
        _bindings.Add(b);
        Assert.False(KeyBindings.Rebind(b.Id, key));
        Assert.Equal(KeyChord.Parse("R"), b.Key);
        var action = KeysModel.Build([b], KeyChord.Parse("Insert"), "Kiln", "Menu").SelectMany(g => g.Actions).Single(a => a.Id == b.Id);
        Assert.False(action.Accepts(KeyDevice.Controller));
    }

    [Fact]
    public void AWindowKeyCaptureStillCancelsOnBAndKeepsWaitingOnTheWheel()
    {
        var b = KeyBindings.RegisterWindowKey("test.window." + Guid.NewGuid().ToString("N"), "R");
        _bindings.Add(b);
        var action = KeysModel.Build([b], KeyChord.Parse("Insert"), "Kiln", "Menu").SelectMany(g => g.Actions).Single(a => a.Id == b.Id);
        var page = new PageKeys();
        FakeUiTable.MenuOpen = true;
        try
        {
            page.StartCapture(action, KeyDevice.Keyboard);
            UiEngine.Key(Key(MouseKeys.WheelUp, 0, captured: true));
            Assert.True(page.Capture.Armed);
            Assert.Equal(KeyChord.Parse("R"), b.Key);
            UiEngine.Key(Key(PadKeys.B, 0, captured: true));
            Assert.False(page.Capture.Armed);
            Assert.Equal(KeyChord.Parse("R"), b.Key);
        }
        finally { UiEngine.ResetCaptureForTests(); FakeUiTable.MenuOpen = false; }
    }

    [Theory]
    [InlineData("Pad:Y")]
    [InlineData("Mouse4")]
    [InlineData("WheelUp")]
    public void AWindowKeyRefusesUnsupportedDefaultsAndRepairsOldSavedBindings(string key)
    {
        var id = "test.window." + Guid.NewGuid().ToString("N");
        Assert.Throws<ArgumentException>(() => KeyBindings.RegisterWindowKey(id, key));
        var old = KeyBindings.Register(id, key, null);
        _bindings.Add(old);
        Assert.True(KeyBindings.Rebind(id, key));
        old.Dispose();
        var b = KeyBindings.RegisterWindowKey(id, "R");
        _bindings.Add(b);
        Assert.Equal(KeyChord.Parse("R"), b.Key);
    }

    [Fact]
    public void TheHintShowsTheKeyThePlayerChose()
    {
        var b = KeyBindings.RegisterWindowKey("test.window." + Guid.NewGuid().ToString("N"), "Ctrl+S", null, "Tests");
        _bindings.Add(b);
        Assert.Equal(KeyChord.Parse("Ctrl+S").ToString(), KeyBindings.HintKey(b));
        KeyBindings.Rebind(b.Id, KeyChord.Parse("P"));
        Assert.Equal("P", KeyBindings.HintKey(b));
        Assert.False(KeyBindings.Rebind(b.Id, KeyChord.Parse("Pad:Y")));
        Assert.Equal("P", KeyBindings.HintKey(b));
        KeyBindings.Rebind(b.Id, KeyChord.None);
        Assert.Null(KeyBindings.HintKey(b));
        Assert.Throws<ArgumentNullException>(() => KeyBindings.HintKey(null!));
    }
}

public sealed partial class UiKeyLetterTests
{
    [GeneratedRegex(@"KILN_UI_KEY_([A-Z])\s*=\s*(\d+)")]
    private static partial Regex LetterRegex();

    [Fact]
    public void TheLettersAreKiln_uisAToZ()
    {
        var header = File.ReadAllText(Path.Combine(Repo(), "native", "core", "abi", "services", "kiln_ui.h"));
        var named = LetterRegex().Matches(header).ToDictionary(m => m.Groups[1].Value, m => int.Parse(m.Groups[2].Value, System.Globalization.CultureInfo.InvariantCulture));
        Assert.Equal(23, named["A"]);
        Assert.Equal(48, named["Z"]);
        for (var c = 'A'; c <= 'Z'; c++)
        {
            var at = 23 + (c - 'A');
            if (c == 'F')
            {
                Assert.Equal(13, (int)UiKey.F);  // F kept its older place; 28 is F as a letter too
                Assert.Equal(at, (int)UiKeyLetters.First + (c - 'A'));
                continue;
            }
            Assert.Equal(at, (int)Enum.Parse<UiKey>(c.ToString()));
        }
        Assert.Equal((UiKey)23, UiKeyLetters.First);
        Assert.Equal((UiKey)48, UiKeyLetters.Last);
    }

    private static string Repo([System.Runtime.CompilerServices.CallerFilePath] string source = "")
    {
        var d = Path.GetDirectoryName(source);
        while (d is not null && !File.Exists(Path.Combine(d, "VERSION"))) d = Path.GetDirectoryName(d);
        return d ?? throw new InvalidOperationException("no repository above " + source);
    }
}
