// SPDX-License-Identifier: MIT
// The Keys page's model (lane C4, plate 03; DESIGN.md "Information architecture": "Group actions by owner and show both
// devices. Capture, cancel, reset, and unbind in context. Protect the menu opener. Show key clashes here, with both affected
// actions."), without drawing: the groups, the two device columns, the clashes, and the "press a key" capture's rules.
//
// A binding has one key (KeyBindings, keybinds.json: unchanged): a keyboard or mouse chord shows in the Keyboard column, a
// controller chord ("Pad:LB+A") in the Controller column, and the other column reads Unbound. Binding the other device
// replaces the key. The capture takes presses through UiEngine's capture box (UiEngine.ArmCapture: the window thread gives
// it every press while it is armed and drawn; a frame without the page drops it) with the Keys tab's rules: modifiers wait
// for their key, a punctuation key is saved by its place, LB / RB / LT / RT held make a combination and alone bind on their
// release. Escape and the controller's B cancel (the design's Back); a press of the other device is refused, the page says
// which device it listens for.
#pragma warning disable KILNX033 // the redesign's own use of its experimental surface (tones, hint actions)

namespace Kiln;

/// <summary>A key binding column of the Keys page.</summary>
internal enum KeyDevice
{
    Keyboard = 0,
    Controller = 1,
}

/// <summary>One action on the Keys page.</summary>
/// <param name="Id">The binding's id (shown only behind the raw-ID view).</param>
/// <param name="Name">What it does, in words.</param>
/// <param name="Group">Its owner (the binding's category: the mod's name, or Kiln).</param>
/// <param name="Key">The key in use.</param>
/// <param name="Default">The key it was registered with.</param>
/// <param name="Menu">The Kiln menu's own key: keyboard only, never unbound.</param>
/// <param name="Enabled">The binding fires (a mod may switch it off).</param>
/// <param name="Window">A window key's mod (<see cref="KeyBinding.WindowOnly"/>); null for every other binding. Window
/// keys accept only keyboard keys, since mouse and controller inputs navigate their windows.</param>
internal sealed record KeyAction(string Id, string Name, string Group, KeyChord Key, KeyChord Default, bool Menu, bool Enabled,
    string? Window = null)
{
    /// <summary>The key differs from the default.</summary>
    public bool Changed => Key != Default;

    /// <summary>The key shown in a column: the binding's key when it is that device's, else none.</summary>
    public KeyChord On(KeyDevice d) => d == KeyDevice.Controller == Key.IsPad ? Key : KeyChord.None;

    /// <summary>The column may be captured into (the menu's key is never a controller button).</summary>
    public bool Accepts(KeyDevice d) => !((Menu || Window is not null) && d == KeyDevice.Controller);
}

/// <summary>A group of the Keys page: one owner's actions.</summary>
internal sealed record KeyGroup(string Name, IReadOnlyList<KeyAction> Actions)
{
    public bool AnyChanged => Actions.Any(a => a.Changed);
}

/// <summary>The Keys page's model.</summary>
internal static partial class KeysModel
{
    /// <summary>The page's groups: Kiln's first with the menu's key on top, then the other owners by name; each owner's actions
    /// in the order they were registered.</summary>
    public static IReadOnlyList<KeyGroup> Build(IEnumerable<KeyBinding> bindings, KeyChord menuKey, string kiln, string menuName)
    {
        var all = bindings.ToArray();
        return WithWindows(Build(all.Select(b => (b.Id, b.Description, b.Category, b.Key, b.Default, b.Enabled)), menuKey, kiln, menuName), all);
    }

    /// <summary><see cref="Build(IEnumerable{KeyBinding}, KeyChord, string, string)"/> over plain rows (the tests').</summary>
    public static IReadOnlyList<KeyGroup> Build(IEnumerable<(string Id, string Description, string Category, KeyChord Key, KeyChord Default, bool Enabled)> rows,
        KeyChord menuKey, string kiln, string menuName)
    {
        var groups = new List<(string Name, List<KeyAction> Actions)>();
        var menu = new KeyAction(KeyBindings.MenuId, menuName, kiln, menuKey, KeyBindings.MenuDefault, true, true);
        groups.Add((kiln, [menu]));
        foreach (var r in rows)
        {
            var group = string.IsNullOrWhiteSpace(r.Category) ? kiln : r.Category.Trim();
            var at = groups.FindIndex(g => string.Equals(g.Name, group, StringComparison.CurrentCultureIgnoreCase));
            if (at < 0)
            {
                groups.Add((group, []));
                at = groups.Count - 1;
            }
            groups[at].Actions.Add(new KeyAction(r.Id, NameOf(r.Id, r.Description), groups[at].Name, r.Key, r.Default, false, r.Enabled));
        }
        var first = groups[0];
        var rest = groups.Skip(1).OrderBy(g => g.Name, StringComparer.CurrentCultureIgnoreCase);
        return [new KeyGroup(first.Name, first.Actions), .. rest.Select(g => new KeyGroup(g.Name, g.Actions))];
    }

    /// <summary>The groups whose owner's name (the mod's name, or Kiln) contains <paramref name="term"/>, any case, each with all its
    /// actions and in the page's order; every group, the same list, for an empty or blank term. The match is on what the
    /// player sees over each group, not on its actions' names or ids.</summary>
    public static IReadOnlyList<KeyGroup> Filter(IReadOnlyList<KeyGroup> groups, string? term)
    {
        var t = term?.Trim();
        if (string.IsNullOrEmpty(t)) return groups;
        return groups.Where(g => g.Name.Contains(t, StringComparison.OrdinalIgnoreCase)).ToArray();
    }

    /// <summary>The key columns' widths in UI units (plate 03: 146 and 135, never narrower), grown to the widest key cap
    /// (<paramref name="widestKey"/>, its cap's width) and the widest controller combination in words (<paramref
    /// name="widestPad"/>) plus their cells' padding, so a long chord is not cut; together never more than half the row
    /// (<paramref name="row"/>), so the action's name keeps the rest. Nothing a player drags.</summary>
    public static (float Keyboard, float Controller) Columns(float widestKey, float widestPad, float row)
    {
        var key = Math.Max(146f, widestKey + 24);
        var pad = Math.Max(135f, widestPad + 24);
        var most = Math.Max(281f, row * 0.5f);  // the plate's two columns fit at any size
        if (key + pad > most)
        {
            // share what there is in proportion, neither under the plate's width
            var over = key + pad - most;
            var growK = key - 146;
            var growP = pad - 135;
            var grow = growK + growP;
            if (grow > 0)
            {
                key -= over * growK / grow;
                pad -= over * growP / grow;
            }
        }
        return (Math.Max(146f, key), Math.Max(135f, pad));
    }

    /// <summary>What an action is called: its description, or its id in words when it has none (a binding registered without
    /// one gets its id as its description).</summary>
    public static string NameOf(string id, string? description) =>
        string.IsNullOrWhiteSpace(description) || description == id ? TextFit.Humanize(id) : description.Trim();

    /// <summary>The actions that share a key with another enabled action, by key (None never clashes).</summary>
    public static IReadOnlyDictionary<KeyChord, IReadOnlyList<KeyAction>> Clashes(IEnumerable<KeyGroup> groups)
    {
        var by = new Dictionary<KeyChord, List<KeyAction>>();
        foreach (var a in groups.SelectMany(g => g.Actions))
        {
            if (a.Key.IsNone || !a.Enabled) continue;
            if (!by.TryGetValue(a.Key, out var list)) by[a.Key] = list = [];
            list.Add(a);
        }
        return by.Where(pair => pair.Value.Count > 1).ToDictionary(pair => pair.Key, pair => (IReadOnlyList<KeyAction>)pair.Value);
    }

    /// <summary>The other actions on the same key as <paramref name="a"/> (empty: no clash).</summary>
    public static IReadOnlyList<KeyAction> SharedWith(KeyAction a, IReadOnlyDictionary<KeyChord, IReadOnlyList<KeyAction>> clashes) =>
        !a.Key.IsNone && a.Enabled && clashes.TryGetValue(a.Key, out var list) ? list.Where(x => x.Id != a.Id).ToArray() : [];

    /// <summary>The controller button a pad chord shows as a glyph ("Pad:Y" -> Y), or null for a chord drawn as words (a
    /// combination, a stick, the d-pad).</summary>
    public static UiHintAction? Glyph(KeyChord k)
    {
        if (!k.IsPad || (k.Mods & PadKeys.Mods) != 0) return null;
        return k.VirtualKey switch
        {
            PadKeys.A => UiHintAction.Confirm,
            PadKeys.B => UiHintAction.Back,
            0x20E => UiHintAction.Alt,     // X
            0x20F => UiHintAction.Search,  // Y
            PadKeys.LB => UiHintAction.Previous,
            PadKeys.RB => UiHintAction.Next,
            PadKeys.LT => UiHintAction.LeftTrigger,
            PadKeys.RT => UiHintAction.RightTrigger,
            _ => null,
        };
    }

    /// <summary>A pad chord in words ("Pad:LB+A" -> "LB + A"; "Pad:Up" -> "D-pad up").</summary>
    public static string PadWords(KeyChord k)
    {
        if (!k.IsPad) return "";
        var name = PadKeys.Name(k.VirtualKey, k.Mods)[PadKeys.Prefix.Length..];
        return string.Join(" + ", name.Split('+').Select(p => p switch
        {
            "Up" => KilnText.T("keyspage.pad.up"),
            "Down" => KilnText.T("keyspage.pad.down"),
            "Left" => KilnText.T("keyspage.pad.left"),
            "Right" => KilnText.T("keyspage.pad.right"),
            "LS" => KilnText.T("keyspage.pad.ls"),
            "RS" => KilnText.T("keyspage.pad.rs"),
            "Start" => KilnText.T("keyspage.pad.start"),
            "Back" => KilnText.T("keyspage.pad.back"),
            _ => p,
        }));
    }
}

/// <summary>What a press did to the Keys page's capture (window thread).</summary>
internal enum CaptureStep
{
    /// <summary>Taken while waiting (a modifier, a held shoulder button, a repeat): keep waiting.</summary>
    Wait,
    /// <summary>The other device's press: refused, keep waiting.</summary>
    Refused,
    /// <summary>A wheel notch in the Controller column: the page scrolls, keep waiting.</summary>
    Pass,
    /// <summary>Escape or the controller's B: the capture ends, nothing changes.</summary>
    Cancel,
    /// <summary>The new key: the capture ends.</summary>
    Bind,
}

/// <summary>The Keys page's "press a key" (one at a time). Armed and cancelled on the render thread; presses arrive on the
/// window thread (UiEngine's capture box). Pure apart from the clock.</summary>
internal sealed class KeyCapture
{
    private readonly object _lock = new();
    private string? _id;
    private KeyDevice _device;
    private uint _held;      // LB, RB, LT or RT went down in the Controller column: held for a combination, or alone on release
    private long _heldAt;    // when (Clock) it went down
    private bool _heldSeen;  // the render thread's view of the buttons showed it held since
    private string? _refusal;
    private long _refusedAt = long.MinValue;

    /// <summary>How long a shoulder button the render thread never saw held waits before it counts as let go (a tap shorter
    /// than a frame): the press comes from the game's controller poll, the render thread's view of the buttons is latched
    /// once a frame, so a press can be newer than the view the page reads.</summary>
    internal const int UnseenReleaseMs = 250;

    /// <summary>How long after a refused press the page ignores an activation of the listening cell (the refused Enter, Space
    /// or A reaches ImGui's navigation too).</summary>
    internal const int RefusedMs = 300;

    /// <summary>Milliseconds, monotonic (the tests set it).</summary>
    internal Func<long> Clock { get; init; } = static () => Environment.TickCount64;

    /// <summary>The binding waiting for its key, or null.</summary>
    public string? Id
    {
        get { lock (_lock) return _id; }
    }

    /// <summary>The column it listens on.</summary>
    public KeyDevice Device
    {
        get { lock (_lock) return _device; }
    }

    /// <summary>Why the last press was refused (a Kiln text key), or null.</summary>
    public string? Refusal
    {
        get { lock (_lock) return _refusal; }
    }

    /// <summary>A shoulder button or trigger is held for a combination now.</summary>
    public uint Held
    {
        get { lock (_lock) return _held; }
    }

    public bool Armed => Id is not null;

    /// <summary>A press was refused within the last <see cref="RefusedMs"/>.</summary>
    public bool RefusedJustNow
    {
        get
        {
            long at;
            lock (_lock) at = _refusedAt;
            return at != long.MinValue && Clock() - at < RefusedMs;
        }
    }

    public void Arm(string id, KeyDevice device)
    {
        lock (_lock)
        {
            _id = id;
            _device = device;
            _held = 0;
            _refusal = null;
            _refusedAt = long.MinValue;
        }
    }

    public void Cancel()
    {
        lock (_lock)
        {
            _id = null;
            _held = 0;
            _refusal = null;
            _refusedAt = long.MinValue;
        }
    }

    /// <summary>A press while armed (UiEngine's capture box: key downs only, no repeats, modifiers alone already held back
    /// for the keyboard). <paramref name="chord"/> is the new key on <see cref="CaptureStep.Bind"/>.</summary>
    public CaptureStep Take(uint vk, uint scan, KeyMods mods, out KeyChord chord)
    {
        chord = KeyChord.None;
        lock (_lock)
        {
            if (_id is null) return CaptureStep.Pass;
            var pad = PadKeys.IsPad(vk);
            if (!pad && vk == 0x1B) return End(CaptureStep.Cancel);  // Escape
            if (pad && vk == PadKeys.B && (mods & PadKeys.Mods) == 0 && _held == 0) return End(CaptureStep.Cancel);  // B alone: Back
            if (_device == KeyDevice.Keyboard)
            {
                if (pad) return Refuse("keyspage.refused.want_keyboard");
                if (_id == ChatLogKey.Id && (MouseKeys.IsWheel(vk) || MouseKeys.IsButton(vk)))
                    return Refuse("keyspage.refused.chat_log_mouse");  // the chat field gets no mouse buttons
                // a key, or the middle or a side button, or a notch of the wheel; a punctuation key by its place
                chord = new KeyChord(KeyNames.PressCode(vk, scan), mods & (KeyMods.Ctrl | KeyMods.Shift | KeyMods.Alt));
                return End(CaptureStep.Bind);
            }
            // the Controller column (the Keys tab's rules): LB, RB, LT or RT going down is held for a combination (the newest
            // one is let go alone to bind it), any other button binds with the held ones
            if (!pad) return MouseKeys.IsWheel(vk) ? CaptureStep.Pass : Refuse("keyspage.refused.want_pad");
            if (PadKeys.ModOf(vk) != KeyMods.None)
            {
                _held = vk;
                _heldAt = Clock();
                _heldSeen = false;
                return CaptureStep.Wait;
            }
            chord = new KeyChord(vk, mods & PadKeys.Mods);
            return End(CaptureStep.Bind);
        }
    }

    /// <summary>The render thread's look at the controller (the capture box sees no releases): the shoulder button or trigger
    /// held last, let go with no other button pressed meanwhile, binds that button with the ones still held. A button this
    /// view has not shown held yet is not let go (the view can be older than the press) until <see cref="UnseenReleaseMs"/>
    /// passed.</summary>
    public bool Released(PadButtons heldNow, out KeyChord chord)
    {
        chord = KeyChord.None;
        lock (_lock)
        {
            if (_id is null || _held == 0) return false;
            if ((heldNow & ButtonOf(_held)) != 0)
            {
                _heldSeen = true;
                return false;
            }
            if (!_heldSeen && Clock() - _heldAt < UnseenReleaseMs) return false;
            var mods = KeyMods.None;
            if ((heldNow & PadButtons.LB) != 0) mods |= KeyMods.PadLB;
            if ((heldNow & PadButtons.RB) != 0) mods |= KeyMods.PadRB;
            if ((heldNow & PadButtons.LT) != 0) mods |= KeyMods.PadLT;
            if ((heldNow & PadButtons.RT) != 0) mods |= KeyMods.PadRT;
            chord = new KeyChord(_held, mods & ~PadKeys.ModOf(_held));
            End(CaptureStep.Bind);
            return true;
        }
    }

    internal static PadButtons ButtonOf(uint vk) => vk switch
    {
        PadKeys.LB => PadButtons.LB,
        PadKeys.RB => PadButtons.RB,
        PadKeys.LT => PadButtons.LT,
        PadKeys.RT => PadButtons.RT,
        _ => PadButtons.None,
    };

    private CaptureStep End(CaptureStep how)
    {
        _id = null;
        _held = 0;
        _refusal = null;
        return how;
    }

    private CaptureStep Refuse(string why)
    {
        _refusal = why;
        _refusedAt = Clock();
        return CaptureStep.Refused;
    }
}
