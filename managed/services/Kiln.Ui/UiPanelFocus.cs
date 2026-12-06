// SPDX-License-Identifier: MIT
// Keyboard and controller focus for a panel beside the game's crafting and factory screens (0.2.0-dev.32.24). While the
// game's screen is open the game has the keyboard and the controller; a panel there takes only the mouse while the pointer
// is over it (kiln.ui's hover capture, UiEngine.Recount). A mod hands the focus to its panel (Ui.Crafting.FocusPanel, on a key
// or button of its own): the panel counts as a capture (UiEngine.CaptureWanted), so kiln.ui gives Kiln the keyboard, the
// mouse and the controller (the game gets an idle pad and no key messages, and its screen stays open behind), the panel's
// window takes Dear ImGui's focus with the navigation cursor shown (kiln.ui.widgets show_focus), and the d-pad, the arrows,
// A and Enter work its widgets. Escape or B (unless a widget of the panel had the press: a drop-down open, a field or a
// slider's number typed in), a click outside the panel, the panel not drawn, the screen closing or the panel disposed give
// the focus back to the game's screen. Render thread except FocusPanel / ReturnFocus / PanelFocused (any thread).
using System.Diagnostics.CodeAnalysis;
using System.Runtime.CompilerServices;

#pragma warning disable KILNX033 // this file defines part of the experimental surface

namespace Kiln;

public sealed unsafe partial class UiDraw
{
    /// <summary>
    /// Shows the keyboard and controller focus now (the gold outline on the focused widget), as a d-pad or arrow press
    /// would; it hides again when the pointer moves. For a window that takes the focus on a press of your own (Dear ImGui
    /// shows it only after a navigation move). Nothing on an older kiln.ui. Since 0.2.0-dev.32.24.
    /// </summary>
    [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
    public void ShowFocus()
    {
        var t = WidgetsNative.T3;
        if (t != null && t->ShowFocus != null) t->ShowFocus();
    }
}

public static unsafe partial class Ui
{
    public static partial class Crafting
    {
        // AddPanel's handles and their panels
        private static readonly ConditionalWeakTable<IDisposable, Panel> Handles = new();

        // the panel that has the keyboard and the controller, the frames it still has to take the window focus and show the
        // focus in, whether it was drawn this frame, and the left button as last seen (a click outside it gives the focus back)
        private static volatile Panel? _focus;
        private static int _focusFrames;
        private static bool _focusDrawn, _buttonWas;

        /// <summary>
        /// Gives the keyboard and the controller to <paramref name="panel"/> (what <see cref="AddPanel"/> returned) while the
        /// game's crafting or factory screen beside it stays open: the panel's window takes the focus with the gold outline
        /// shown, the d-pad and the arrows move through its widgets and A / Enter use them, and the game's screen gets no key
        /// or button until the focus goes back. Escape or B gives it back (after a drop-down, a field or a slider's number of
        /// the panel had that press), as does a click outside the panel, the panel not being drawn (its
        /// <see cref="CraftingPanelOptions.When"/> said no), the screen closing or the panel being disposed; or call
        /// <see cref="ReturnFocus"/>. False when the panel is not shown now, takes no input
        /// (<see cref="CraftingPanelOptions.Interactive"/> false), or is not one of yours. Call it from a key or button of
        /// your own (<see cref="KeyBindings.Register(string, string, Action?, string?, string?)"/> with
        /// <see cref="KeyBinding.OnGameScreens"/>: a key works on the game's screens only with it; a controller button does
        /// either way). Any thread. Since 0.2.0-dev.32.24.
        /// </summary>
        [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
        public static bool FocusPanel(IDisposable panel)
        {
            ArgumentNullException.ThrowIfNull(panel);
            if (!Handles.TryGetValue(panel, out var p)) return false;
            lock (Lock)
            {
                if (!Focusable(p)) return false;  // disposal/unload uses the same lock
                _focus = p;
                _focusFrames = 2;  // the window's focus, then the outline once it is the focused window
            }
            UiEngine.Recount();
            return true;
        }

        /// <summary>Whether <paramref name="panel"/> has the keyboard and the controller now (<see cref="FocusPanel"/>).
        /// Any thread.</summary>
        [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
        public static bool PanelFocused(IDisposable panel)
        {
            ArgumentNullException.ThrowIfNull(panel);
            return Handles.TryGetValue(panel, out var p) && ReferenceEquals(_focus, p);
        }

        /// <summary>Gives the keyboard and the controller back to the game's screen from whichever panel has them (none:
        /// nothing). Any thread. Since 0.2.0-dev.32.24.</summary>
        [Experimental("KILNX033", UrlFormat = "https://github.com/frostdev-ops/kiln/blob/main/docs/kiln/modding/analyzers.md#kilnx033")]
        public static void ReturnFocus()
        {
            if (_focus is null) return;
            LetGo(null);
            UiEngine.Recount();
        }

        /// <summary>The focused panel's part of the capture (UiEngine.CaptureWanted): 1 while a panel that is shown has the
        /// focus. Any thread; no lock.</summary>
        internal static uint FocusCapture => _focus is { } p && Focusable(p) ? 1u : 0u;

        private static bool Focusable(Panel p) => !p.Disposed && p.Options.Interactive && _visible && Shows(p);

        /// <summary>Drops the focus of <paramref name="p"/> (null: of any panel). Recount is the caller's.</summary>
        private static void LetGo(Panel? p)
        {
            lock (Lock)
                if (p is null || ReferenceEquals(_focus, p))
                {
                    _focus = null;
                    _focusFrames = 0;
                }
        }

        // render thread, before the panel's window: the focused one takes the window focus (and appears focused)
        private static uint FocusBefore(UiDraw ui, Panel p, uint flags)
        {
            if (!ReferenceEquals(_focus, p)) return flags;
            flags &= ~ImGuiFlags.NoFocusOnAppearing;
            if (_focusFrames == 2) ui.FocusNextWindow();
            return flags;
        }

        // render thread, inside the panel's window after its drawing: the outline shown once it is focused; Esc / B or a
        // click outside it give the focus back
        private static void FocusAfter(UiDraw ui, Panel p)
        {
            if (!ReferenceEquals(_focus, p)) return;
            _focusDrawn = true;
            if (!Focusable(p)) { ReturnFocus(); return; }
            if (_focusFrames > 0 && --_focusFrames == 0) ui.ShowFocus();
            var back = ui.KeyPressed(UiKey.Escape) | ui.KeyPressed(UiKey.GamepadB, claim: true);
            var button = ui.ButtonHeld(UiMouseButton.Left) || ui.ButtonHeld(UiMouseButton.Right);
            var clickedOut = button && !_buttonWas && ui.Pointer is { } at && !Inside(ui.WindowRect, at.X, at.Y);
            _buttonWas = button;
            if ((back && !UiWidgets.HeldBack(ui.FrameNumber)) || clickedOut) ReturnFocus();
        }

        // render thread, after every panel: a focused panel that was not drawn lets go
        private static void FocusFrameEnd()
        {
            var drawn = _focusDrawn;
            _focusDrawn = false;
            if (_focus is not null && !drawn) ReturnFocus();
        }

        internal static bool Inside((float X, float Y, float Width, float Height) r, float x, float y) =>
            x >= r.X && y >= r.Y && x < r.X + r.Width && y < r.Y + r.Height;

        /// <summary>Forgets the focus (tests).</summary>
        internal static void ResetFocusForTests()
        {
            LetGo(null);
            (_focusDrawn, _buttonWas) = (false, false);
        }
    }
}
