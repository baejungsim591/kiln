// SPDX-License-Identifier: MIT
// kiln.ui's window_state slot (GitHub issue 149): a window as Dear ImGui has it now, for Kiln.Ui's window docking
// (managed/services/Kiln.Ui/UiDock.cs). Included by draw_slots.h inside its anonymous namespace (the service table and
// the preview shim share it). Frame callbacks only, like every drawing slot. Read only: it never makes a window.

// One of the window's resize grips or borders is the active id: the player holds it (ImGui keeps the id active while
// the button is held, also on frames where the pointer does not move).
bool window_resizing(ImGuiWindow* w) {
    const ImGuiID active = ImGui::GetActiveID();
    if (active == 0) return false;
    for (int n = 0; n < 4; ++n)
        if (active == ImGui::GetWindowResizeCornerID(w, n)) return true;
    for (int d = 0; d < 4; ++d)
        if (active == ImGui::GetWindowResizeBorderID(w, static_cast<ImGuiDir>(d))) return true;
    return false;
}

bool KILN_CALL t_window_state(KilnStr name, KilnUiWindowState* out) {
    if (!out || out->size < sizeof(KilnUiWindowState)) return false;
    KilnUiWindowState s{};
    s.size = out->size;
    bool found = false;
    if (kui::in_frame()) {
        ImGuiContext& g = *ImGui::GetCurrentContext();
        ImGuiWindow* w = nullptr;
        if (name.len == 0) w = g.CurrentWindow ? g.CurrentWindow->RootWindow : nullptr;
        else if (name.ptr && !std::memchr(name.ptr, 0, name.len))
            w = ImGui::FindWindowByID(ImHashStr(name.ptr, name.len));  // FindWindowByName, with the length ("###" resets the hash)
        if (w) {
            found = true;
            s.flags = KILN_UI_WINDOW_STATE_EXISTS;
            if (g.MovingWindow && g.MovingWindow->RootWindow == w) s.flags |= KILN_UI_WINDOW_STATE_MOVING;
            if (window_resizing(w)) s.flags |= KILN_UI_WINDOW_STATE_RESIZING;
            s.x = w->Pos.x;
            s.y = w->Pos.y;
            s.width = w->Size.x;
            s.height = w->Size.y;
        }
    }
    std::memcpy(out, &s, sizeof s);  // a larger record (a newer caller) keeps its tail
    return found;
}

// is_window_hovered (0.2.0-dev.32.28): Dear ImGui's own hover test for the window being drawn, for Kiln.Ui's scroll rail
// (managed/services/Kiln.Ui/UiKitRail.cs): a press on a window lying over the rail's strip is that window's, not the list's.
//  - ChildWindows: the window's own child windows count as it (the rail sits in its list's child region, and a child
//    inside that region under the strip still is the list).
//  - NoPopupHierarchy: a popup the window opened is not its child, so a popup or a menu over the strip never counts.
//  - Never AllowWhenBlockedByPopup: while a popup or a modal has the focus, the windows under it are not hovered.
//  - No AllowWhenBlockedByActiveItem: while another item is held, nothing else is hovered (the window's own move excepted).
// A window drawn with NoMouseInputs (KILN_UI_WINDOW_NO_INPUTS) is skipped by ImGui's hover search, so it never answers true
// itself; its child windows are windows of their own (ImGui does not pass the flag down) and answer as usual.
bool KILN_CALL t_is_window_hovered() {
    IN_FRAME(false);
    return ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_NoPopupHierarchy);
}
