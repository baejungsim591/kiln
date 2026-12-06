// SPDX-License-Identifier: MIT
// The chat's hints for a controller (lane chat-pad, GitHub #44 phase 5): with a controller used last, the completion
// list's hint names the controller's buttons that do its keys' work in the game's chat field (native/services/ui/
// chat_keys.h Router::pad: RB completes as Tab, B closes the list as Esc), in the glyph family's words. Render thread.
#pragma warning disable KILNX033 // UiWidgetInput / UiGlyphFamily: Kiln's own experimental surface

namespace Kiln;

internal static class ChatPadHints
{
    /// <summary>The names of the buttons that complete (XInput's RB) and close the list (XInput's B, the east face
    /// button: the Switch's A).</summary>
    internal static (string Next, string Back) Buttons(UiGlyphFamily family) => family switch
    {
        UiGlyphFamily.PlayStation => ("R1", "Circle"),
        UiGlyphFamily.Switch => ("R", "A"),
        _ => ("RB", "B"),
    };

    /// <summary>The completion list's hint: the controller's buttons when it was used last, else the keys.</summary>
    internal static string Completion(in UiWidgetInput input) =>
        Completion(input, input.Device == UiInputDevice.Gamepad && UiNative.ChatPadEnabled());

    /// <summary>An open chat line choices list's hint (ChatActionPopup, 0.2.0-dev.32.13: Router's choices keys): the
    /// controller's buttons when it was used last (D-pad moves, the south face button runs, the east one closes), else
    /// the keys.</summary>
    internal static string Choices(in UiWidgetInput input) =>
        Choices(input, input.Device == UiInputDevice.Gamepad && UiNative.ChatPadEnabled());

    internal static string Choices(in UiWidgetInput input, bool padEnabled)
    {
        if (input.Device != UiInputDevice.Gamepad || !padEnabled) return KilnText.T("chat.choice.keys");
        var (_, back) = Buttons(input.Glyphs);
        var pick = input.Glyphs switch { UiGlyphFamily.PlayStation => "Cross", UiGlyphFamily.Switch => "B", _ => "A" };
        return KilnText.T("chat.choice.keys_pad", ("pick", pick), ("back", back));
    }

    /// <summary>The chat log panel's key hint (#44 S4.2): the controller's buttons when it was used last (D-pad chooses, the
    /// shoulders page, the south face button puts the line in the field, the west one the next filter, the east one steps
    /// back), else the keys.</summary>
    internal static string Log(in UiWidgetInput input) =>
        Log(input, input.Device == UiInputDevice.Gamepad && UiNative.ChatPadEnabled());

    internal static string Log(in UiWidgetInput input, bool padEnabled)
    {
        if (input.Device != UiInputDevice.Gamepad || !padEnabled) return KilnText.T("chat.log.keys");
        var (_, back) = Buttons(input.Glyphs);
        var (pick, filter, page) = input.Glyphs switch
        {
            UiGlyphFamily.PlayStation => ("Cross", "Square", "L1/R1"),
            UiGlyphFamily.Switch => ("B", "Y", "L/R"),
            _ => ("A", "X", "LB/RB"),
        };
        return KilnText.T("chat.log.keys_pad", ("page", page), ("pick", pick), ("filter", filter), ("back", back));
    }

    // The native switch is authoritative (including environment overrides); older native code fails closed.
    internal static string Completion(in UiWidgetInput input, bool padEnabled)
    {
        if (input.Device != UiInputDevice.Gamepad || !padEnabled) return KilnText.T("chat.completion.hint");
        var (next, back) = Buttons(input.Glyphs);
        return KilnText.T("chat.completion.hint_pad", ("next", next), ("back", back));
    }
}
