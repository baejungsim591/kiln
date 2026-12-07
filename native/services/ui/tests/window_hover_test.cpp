// SPDX-License-Identifier: MIT
// kiln.ui's is_window_hovered slot (draw_slots_window.inl, 0.2.0-dev.32.28) on a headless Dear ImGui context under
// ASan/UBSan, with real windows and a real mouse: what Kiln.Ui's scroll rail (UiKitRail.cs) asks at a press to know the
// press is its list's and not the press of a window lying over the rail's strip. Played: nothing outside a frame callback;
// the pointer over the list's child region (asked from inside the child, and from the window around it); over the window
// but not the child; a window (a confirmation dialog) over the strip, the rail's window no longer the hovered one, and the
// dialog's own answer; the same spot once the dialog is gone; a child window of the list's own under the strip still the
// list; a popup the list opened over the strip, and the list blocked while it is open (never allowed through); a list
// drawn with NoInputs, which ImGui skips when it looks for the hovered window; another item held (a pressed button)
// blocking it, and the press on the list's empty space the rail sees in the frame of the press; no pointer over the
// overlay; and the table's append-only layout.
#include "../draw_slots.h"
#include <cmath>
#include <cstdio>
#include <cstring>

namespace kui {
bool drawing = false;
bool in_frame() { return drawing; }
void style_push(uint32_t) {}
void style_pop() {}
bool style_push_font(uint32_t) { return false; }
void image_draw(KilnHandle, float, float) {}
bool image_button(const char*, KilnHandle, float, float) { return false; }
}  // namespace kui

static_assert(offsetof(KilnUiApi, draw_scope_end) == 1120 && offsetof(KilnUiApi, is_window_hovered) == 1128 &&
              sizeof(KilnUiApi) == 1136);  // draw scopes (0.2.0-dev.32.17), then is_window_hovered (0.2.0-dev.32.28)

static int g_fail = 0, g_checks = 0;
#define CHECK(cond)                                                     \
    do {                                                                \
        ++g_checks;                                                     \
        if (!(cond)) {                                                  \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            ++g_fail;                                                   \
        }                                                               \
    } while (0)

static void move(float x, float y) { ImGui::GetIO().AddMousePosEvent(x, y); }
static void button(bool down) { ImGui::GetIO().AddMouseButtonEvent(0, down); }

// The page: a window at (100, 100), 400 x 300, with a 380 x 250 child region "list" at (110, 140) (the rail's region: it
// asks from inside it), a 100 x 100 child "inner" of the list at (380, 200) under the rail's strip, and a button above the
// list. The dialog is a window at (360, 180), 140 x 120, over the list's right edge and the inner child.
struct Setup {
    bool dialog = false;     // a window over the strip
    bool popup = false;      // a popup the list opened, over the strip
    bool close_popup = false;
    bool list_no_inputs = false;  // the list's child region drawn with NoInputs
};
struct Seen {
    bool list = false;    // asked from inside the list's child region, after its content
    bool inner = false;   // asked from inside the list's own child window
    bool page = false;    // asked from the page, outside the child
    bool dialog = false;  // asked from inside the dialog
    bool popup = false;   // asked from inside the popup
    bool held = false;    // the button above the list is held
};

static Seen frame(const Setup& cfg) {
    Seen s;
    ImGui::GetIO().DeltaTime = 1.0f / 60;
    ImGui::NewFrame();
    kui::drawing = true;
    ImGui::SetNextWindowPos(ImVec2(100, 100), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(400, 300), ImGuiCond_Always);
    const ImGuiWindowFlags page_flags = ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                                  ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoCollapse;
    ImGui::Begin("Page###kiln.hover.page", nullptr, page_flags);
    ImGui::SetCursorScreenPos(ImVec2(110, 110));
    ImGui::Button("hold", ImVec2(60, 20));
    s.held = ImGui::IsItemActive();
    ImGui::SetCursorScreenPos(ImVec2(110, 140));
    ImGui::BeginChild("list", ImVec2(380, 250), ImGuiChildFlags_Borders,
                      ImGuiWindowFlags_NoScrollbar | (cfg.list_no_inputs ? ImGuiWindowFlags_NoMouseInputs : 0));
    ImGui::Text("a long list");
    ImGui::SetCursorScreenPos(ImVec2(380, 200));
    ImGui::BeginChild("inner", ImVec2(100, 100), ImGuiChildFlags_Borders, ImGuiWindowFlags_NoScrollbar);
    s.inner = kui_draw::t_is_window_hovered();
    ImGui::EndChild();
    if (cfg.close_popup && ImGui::IsPopupOpen("rowmenu")) ImGui::ClosePopupToLevel(0, true);
    if (cfg.popup) {
        if (!ImGui::IsPopupOpen("rowmenu")) ImGui::OpenPopup("rowmenu");
        ImGui::SetNextWindowPos(ImVec2(360, 330), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(120, 50), ImGuiCond_Always);
        if (ImGui::BeginPopup("rowmenu", ImGuiWindowFlags_NoSavedSettings)) {
            ImGui::Text("a row's menu");
            s.popup = kui_draw::t_is_window_hovered();
            ImGui::EndPopup();
        }
    }
    s.list = kui_draw::t_is_window_hovered();  // the rail's call: last in the region's own child window
    ImGui::EndChild();
    s.page = kui_draw::t_is_window_hovered();
    ImGui::End();
    if (cfg.dialog) {
        ImGui::SetNextWindowPos(ImVec2(360, 180), ImGuiCond_Always);
        ImGui::SetNextWindowSize(ImVec2(140, 120), ImGuiCond_Always);
        ImGui::Begin("Dialog###kiln.hover.dialog", nullptr, ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoResize |
                                                              ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse);
        ImGui::Text("Are you sure?");
        s.dialog = kui_draw::t_is_window_hovered();
        ImGui::End();
    }
    kui::drawing = false;
    ImGui::Render();
    return s;
}

// The pointer at (x, y) for two frames (hover is read from the windows of the frame before), then the answers.
static Seen at(float x, float y, const Setup& cfg = {}) {
    move(x, y);
    frame(cfg);
    return frame(cfg);
}

int main() {
    // ---- before any ImGui context, and outside a frame callback: false, and never into ImGui ----
    CHECK(!kui_draw::t_is_window_hovered());

    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(1280, 720);
    unsigned char* pixels = nullptr;
    int fw = 0, fh = 0;
    io.Fonts->AddFontDefault();
    io.Fonts->GetTexDataAsRGBA32(&pixels, &fw, &fh);
    move(10, 10);
    frame({});
    CHECK(!kui_draw::t_is_window_hovered());  // between frames, with the pointer anywhere

    // ---- no pointer over the overlay: nothing is hovered ----
    move(-FLT_MAX, -FLT_MAX);
    frame({});
    Seen s = frame({});
    CHECK(!s.list && !s.inner && !s.page);

    // ---- over the list: its child region answers true, and so does the window around it (the child is its own) ----
    s = at(200, 250);
    CHECK(s.list);
    CHECK(!s.inner);  // the inner child is not under the pointer there
    CHECK(s.page);

    // ---- over the page but not over the list: the page, not the list ----
    s = at(300, 112);  // the strip above the list, beside the button
    CHECK(!s.list && !s.inner);
    CHECK(s.page);
    s = at(104, 250);  // the page's own margin, left of the list
    CHECK(!s.list);

    // ---- over the window's child window that lies under the rail's strip: still the list ----
    s = at(420, 250);
    CHECK(s.inner && s.list && s.page);

    // ---- a dialog over the strip: the list is not the hovered window there, and the dialog is ----
    Setup dlg;
    dlg.dialog = true;
    s = at(420, 250, dlg);  // over the dialog and the inner child
    CHECK(!s.list && !s.inner && !s.page);
    CHECK(s.dialog);
    s = at(485, 200, dlg);  // over the dialog, the list's right edge
    CHECK(!s.list && !s.page && s.dialog);
    // beside the dialog the list is the hovered window as before
    s = at(200, 250, dlg);
    CHECK(s.list && s.page && !s.dialog);
    s = at(354, 250, dlg);  // one pixel left of the dialog's edge
    CHECK(s.list && !s.dialog);
    // the dialog gone: the same spot is the list's again
    s = at(485, 200);
    CHECK(s.list && s.page);

    // ---- a popup the list opened, over the strip: it is another window, not the list's child; and while it is open the
    // windows under it are blocked, wherever the pointer is (never allowed through) ----
    Setup pop;
    pop.popup = true;
    move(420, 350);
    frame(pop);
    frame(pop);
    s = frame(pop);
    CHECK(s.popup);  // over the popup
    CHECK(!s.list && !s.page);
    s = at(200, 250, pop);  // on the list, away from the popup
    CHECK(!s.list && !s.page && !s.popup);
    Setup shut;
    shut.close_popup = true;
    s = at(200, 250, shut);  // closed: the list is the hovered window again
    CHECK(s.list && s.page);

    // ---- a list drawn with NoInputs (not interactive) ignores the pointer: the window behind it is the hovered one ----
    Setup quiet;
    quiet.list_no_inputs = true;
    s = at(200, 250, quiet);
    CHECK(!s.list && s.page);

    // ---- another item held: nothing else is hovered while the button is pressed (the rail's press frame has none) ----
    s = at(140, 120);  // over the button
    CHECK(!s.list && s.page);  // the button is the page's own item: the page is the hovered window
    button(true);
    s = frame({});
    CHECK(s.held);
    move(200, 250);  // dragged onto the list with the button still held
    s = frame({});
    s = frame({});
    CHECK(s.held && !s.list && !s.page);
    button(false);
    frame({});
    s = frame({});
    CHECK(!s.held && s.list && s.page);

    // ---- a press on the list's empty space: the frame of the press, the rail sees the list as the hovered window ----
    move(200, 250);
    frame({});
    frame({});
    button(true);
    s = frame({});  // the press frame: nothing holds the mouse yet
    CHECK(s.list && s.page);
    s = frame({});  // held on empty space (ImGui's own window-move id, which is exempt, may be active here: no item)
    CHECK(s.list);
    button(false);
    frame({});

    // ---- no pointer again after all that ----
    move(-FLT_MAX, -FLT_MAX);
    frame({});
    s = frame({});
    CHECK(!s.list && !s.page);

    ImGui::DestroyContext();
    std::printf("%d checks, %d failed\n", g_checks, g_fail);
    return g_fail == 0 ? 0 : 1;
}
