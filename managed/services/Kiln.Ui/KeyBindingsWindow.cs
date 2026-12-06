// SPDX-License-Identifier: MIT
// Window keys (0.2.0-dev.32.23): a mod's letter shortcut for its own windows ("R: refresh", "P: pause") that the player sees,
// changes and resets on Kiln's Keys page like every binding, and that fires only while that mod's window has the input
// (never in play or on the game's screens). Multiple mods' windows can be open together, so their keys still clash on the
// Keys page. Letters read straight from Dear ImGui (UiDraw.KeyPressed with UiKey.A..Z) are there too, for what the player is not meant to change.
#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

public sealed partial class KeyBinding
{
    /// <summary>A window key (<see cref="KeyBindings.RegisterWindowKey"/>): it fires only while one of its mod's windows or
    /// screens has the input (the top Kiln screen is its mod's, or no screen is open and one of its mod's interactive
    /// windows is), never during play or on the game's screens. Keyboard keys only: mouse and controller inputs navigate
    /// the window and cannot be bound to it. Since 0.2.0-dev.32.23.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool WindowOnly { get; internal set; }
}

public static partial class KeyBindings
{
    /// <summary>
    /// Registers a window key: a shortcut of your mod's windows (<paramref name="defaultKey"/> "R", "Ctrl+S") that the player
    /// sees and can change on Kiln's Keys page with your mod's other keys, and that fires only while one of your windows or
    /// screens has the input (<see cref="KeyBinding.WindowOnly"/>), not while a text field has the keyboard. Read it in your
    /// draw callback with <see cref="UiDraw.KeyPressed(KeyBinding)"/> (or give it an <see cref="KeyBinding.OnPress"/>), and
    /// show the key in your hint bar with <see cref="HintKey"/>: the player may have moved it. Window keys sharing a key
    /// are clashes too: multiple mods' windows can be open together. Only keyboard keys (or None) are accepted, not mouse
    /// or controller inputs, which navigate the window. Since 0.2.0-dev.32.23.
    /// </summary>
    /// <example><code>
    /// _refresh = KeyBindings.RegisterWindowKey("ledger.refresh", "R", "Refresh the ledger");
    /// ...
    /// if (ui.KeyPressed(_refresh)) Refresh();
    /// ui.HintBar([new UiHint(UiHintAction.Alt, "Refresh", KeyBindings.HintKey(_refresh)), ...]);
    /// </code></example>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public static KeyBinding RegisterWindowKey(string id, string defaultKey, string? description = null, string? category = null)
    {
        if (!WindowKeySupports(KeyChord.Parse(defaultKey)))
            throw new ArgumentException("A window shortcut uses a keyboard key, not a mouse or controller input.", nameof(defaultKey));
        var b = Register(id, defaultKey, null, description, category);
        b.WindowOnly = true;
        if (!WindowKeySupports(b.Key)) b.Key = b.Default;  // an older saved mouse/pad binding could never fire
        return b;
    }

    /// <summary>Window shortcuts have no delivery path for mouse or controller presses during capture.</summary>
    internal static bool WindowKeySupports(KeyChord key) => !key.IsPad && !MouseKeys.IsButton(key.VirtualKey) && !MouseKeys.IsWheel(key.VirtualKey);

    /// <summary>The keyboard legend of <paramref name="binding"/>'s key for a <see cref="UiHint.Key"/> ("Ctrl+S": its caps),
    /// or null when it is unbound or on a controller (the hint then shows its action's own key).</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public static string? HintKey(KeyBinding binding)
    {
        ArgumentNullException.ThrowIfNull(binding);
        var k = binding.Key;
        return k.IsNone || k.IsPad ? null : k.ToString();
    }
}

public sealed unsafe partial class UiDraw
{
    /// <summary>True once for every press of <paramref name="binding"/>'s key since the last call (<see
    /// cref="KeyBinding.TakePresses"/>): a window key (<see cref="KeyBindings.RegisterWindowKey"/>) read in your draw
    /// callback. Since 0.2.0-dev.32.23.</summary>
    [System.Diagnostics.CodeAnalysis.Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public bool KeyPressed(KeyBinding binding)
    {
        ArgumentNullException.ThrowIfNull(binding);
        return binding.TakePresses() > 0;
    }
}

/// <summary>The letters of <see cref="UiKey"/> (0.2.0-dev.32.23): A to Z, F among them as 28 (UiKey.F is 13).</summary>
internal static class UiKeyLetters
{
    internal const UiKey First = (UiKey)23, Last = (UiKey)48;
}

internal static unsafe partial class UiEngine
{
    /// <summary>A window key of <paramref name="owner"/> fires now (the window thread): Kiln has the input (<paramref
    /// name="captured"/>), the Kiln menu is not open, and the top open screen is the owner's, or no screen is open and an
    /// interactive window of the owner's is. Kiln's own window keys (no owner) follow Kiln's screens and windows.</summary>
    internal static bool WindowKeyFires(ModContext? owner, bool captured)
    {
        if (!captured || Ui.MenuOpen) return false;
        UiScreen[] screens;
        UiWindow[] windows;
        lock (Lock) (screens, windows) = (_screens, _windows);
        return WindowKeyFires(owner, screens.Where(s => s.IsOpen && !s.Disposed).OrderBy(s => s.OpenedAt).Select(s => s.Owner),
            windows.Where(w => w.Open && w.Options.Interactive).Select(w => w.Owner));
    }

    /// <summary>The rule over the owners of the open screens (oldest first) and of the open interactive windows.</summary>
    internal static bool WindowKeyFires(ModContext? owner, IEnumerable<ModContext?> screens, IEnumerable<ModContext?> windows)
    {
        var top = screens.ToArray();
        if (top.Length > 0) return ReferenceEquals(top[^1], owner);
        return windows.Any(w => ReferenceEquals(w, owner));
    }
}

internal static partial class KeysModel
{
    /// <summary>The groups with each window key's mod (<see cref="KeyAction.Window"/>), from the bindings they were built
    /// of.</summary>
    internal static IReadOnlyList<KeyGroup> WithWindows(IReadOnlyList<KeyGroup> groups, IReadOnlyList<KeyBinding> bindings)
    {
        var windows = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var b in bindings)
            if (b.WindowOnly) windows[b.Id] = b.Owner?.Info.Id ?? "kiln";
        if (windows.Count == 0) return groups;
        return groups.Select(g => g with
        {
            Actions = g.Actions.Select(a => windows.TryGetValue(a.Id, out var w) ? a with { Window = w } : a).ToArray(),
        }).ToArray();
    }
}
