// SPDX-License-Identifier: MIT
// The native overlay kiln.ui (native/core/abi/services/kiln_ui.h).
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;

namespace Kiln;

internal static unsafe class UiNative
{
    public const int Ok = 0;

    [StructLayout(LayoutKind.Sequential)]
    public struct Status
    {
        public uint Size;
        public byte Hooked, Device, Swapchain, Window, MenuOpen, Capturing, Drawing, Wine;
        public uint Width, Height, Format, ColorSpace;
        public float DpiScale;
        public uint Subscribers;
        public ulong Presents, FramesDrawn, Swapchains;
        public double FrameMs;
        public fixed byte Error[128];
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Frame
    {
        public uint Size;
        public float Width, Height, DpiScale, DeltaSeconds;
        public byte MenuOpen, Capturing, R0, R1;
        public ulong Number;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Key
    {
        public uint Size, Vk, Scan, Mods;
        public byte Down, Repeat, TextInput, Captured;
    }

    /// <summary>KilnUiScreen (kiln_ui.h).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Screen
    {
        public uint Size;
        public byte UiState, HudScreen, Crafting, Available;
        public uint Interaction, Station, Workshop, Recipe, Language, UiThread;
        public ulong Frame;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<Status*, int> Status;
        public delegate* unmanaged[Cdecl]<ulong, delegate* unmanaged[Cdecl]<Frame*, void*, void>, void*, ulong*, int> SubscribeFrame;
        public delegate* unmanaged[Cdecl]<ulong, delegate* unmanaged[Cdecl]<Key*, void*, byte>, void*, ulong*, int> SubscribeKey;
        public delegate* unmanaged[Cdecl]<ulong, int> Unsubscribe;
        public delegate* unmanaged[Cdecl]<uint, void> SetDemand;
        public delegate* unmanaged[Cdecl]<uint, void> SetCapture;
        public delegate* unmanaged[Cdecl]<int, void> SetMenu;
        public delegate* unmanaged[Cdecl]<uint, uint, void> SetMenuKey;
        public delegate* unmanaged[Cdecl]<uint, byte*, nuint, void> KeyName;
        public delegate* unmanaged[Cdecl]<NativeStr, byte*, uint, byte> Begin;
        public delegate* unmanaged[Cdecl]<void> End;
        public delegate* unmanaged[Cdecl]<NativeStr, void> Text;
        public delegate* unmanaged[Cdecl]<uint, NativeStr, void> TextColored;
        public delegate* unmanaged[Cdecl]<NativeStr, void> TextWrapped;
        public delegate* unmanaged[Cdecl]<NativeStr, void> TextDisabled;
        public delegate* unmanaged[Cdecl]<NativeStr, float, float, byte> Button;
        public delegate* unmanaged[Cdecl]<NativeStr, byte> SmallButton;
        public delegate* unmanaged[Cdecl]<NativeStr, byte*, byte> Checkbox;
        public delegate* unmanaged[Cdecl]<NativeStr, float*, float, float, byte> SliderFloat;
        public delegate* unmanaged[Cdecl]<NativeStr, int*, int, int, byte> SliderInt;
        public delegate* unmanaged[Cdecl]<NativeStr, byte*, nuint, uint, byte> InputText;
        public delegate* unmanaged[Cdecl]<NativeStr, uint, byte> CollapsingHeader;
        public delegate* unmanaged[Cdecl]<NativeStr, byte> TreeNode;
        public delegate* unmanaged[Cdecl]<void> TreePop;
        public delegate* unmanaged[Cdecl]<NativeStr, byte, byte> Selectable;
        public delegate* unmanaged[Cdecl]<void> Separator;
        public delegate* unmanaged[Cdecl]<NativeStr, void> SeparatorText;
        public delegate* unmanaged[Cdecl]<float, float, void> SameLine;
        public delegate* unmanaged[Cdecl]<void> Spacing;
        public delegate* unmanaged[Cdecl]<NativeStr, void> PushId;
        public delegate* unmanaged[Cdecl]<void> PopId;
        public delegate* unmanaged[Cdecl]<float, float, uint, float, float, void> SetNextWindowPos;
        public delegate* unmanaged[Cdecl]<float, float, uint, void> SetNextWindowSize;
        public delegate* unmanaged[Cdecl]<float, void> SetNextWindowBgAlpha;
        public delegate* unmanaged[Cdecl]<float, float, float, NativeStr, void> ProgressBar;
        public delegate* unmanaged[Cdecl]<NativeStr, int, uint, byte> BeginTable;
        public delegate* unmanaged[Cdecl]<NativeStr, uint, float, void> TableSetupColumn;
        public delegate* unmanaged[Cdecl]<void> TableHeadersRow;
        public delegate* unmanaged[Cdecl]<void> TableNextRow;
        public delegate* unmanaged[Cdecl]<byte> TableNextColumn;
        public delegate* unmanaged[Cdecl]<void> EndTable;
        public delegate* unmanaged[Cdecl]<NativeStr, byte> BeginTabBar;
        public delegate* unmanaged[Cdecl]<NativeStr, byte> BeginTabItem;
        public delegate* unmanaged[Cdecl]<void> EndTabItem;
        public delegate* unmanaged[Cdecl]<void> EndTabBar;
        public delegate* unmanaged[Cdecl]<NativeStr, float, float, uint, byte> BeginChild;
        public delegate* unmanaged[Cdecl]<void> EndChild;
        public delegate* unmanaged[Cdecl]<byte> IsItemHovered;
        public delegate* unmanaged[Cdecl]<NativeStr, void> SetTooltip;
        public delegate* unmanaged[Cdecl]<float, float, uint, float, NativeStr, void> DrawText;
        public delegate* unmanaged[Cdecl]<float, float, float, float, uint, float, int, void> DrawRect;
        public delegate* unmanaged[Cdecl]<NativeStr, float, float*, float*, void> TextSize;
        public delegate* unmanaged[Cdecl]<uint*, uint> TakePressedKey;
        // ---- later slots (check Has(...) first) ----
        public delegate* unmanaged[Cdecl]<Screen*, int> GetScreen;
        public delegate* unmanaged[Cdecl]<ulong, delegate* unmanaged[Cdecl]<Screen*, Screen*, void*, void>, void*, ulong*, int> SubscribeScreen;
        public delegate* unmanaged[Cdecl]<ulong, delegate* unmanaged[Cdecl]<Screen*, void*, void>, void*, ulong*, int> SubscribeUiTick;
        public delegate* unmanaged[Cdecl]<ulong, uint, int, NativeStr, delegate* unmanaged[Cdecl]<ulong, void*, void>, void*, ulong*, int> MenuAdd;
        public delegate* unmanaged[Cdecl]<ulong, NativeStr, uint, int> MenuSet;
        public delegate* unmanaged[Cdecl]<uint, void> PushStyle;
        public delegate* unmanaged[Cdecl]<void> PopStyle;
        public delegate* unmanaged[Cdecl]<ulong, void*, nuint, ulong> ImageLoad;
        public delegate* unmanaged[Cdecl]<ulong, uint*, uint*, byte> ImageSize;
        public delegate* unmanaged[Cdecl]<ulong, float, float, void> Image;
        public delegate* unmanaged[Cdecl]<NativeStr, ulong, float, float, byte> ImageButton;
        public delegate* unmanaged[Cdecl]<ulong, void> ImageFree;
        public delegate* unmanaged[Cdecl]<void> SetNextWindowFocus;
        public delegate* unmanaged[Cdecl]<NativeStr, int*, byte*, byte> Combo;
        public delegate* unmanaged[Cdecl]<NativeStr, byte*, nuint, float, float, byte> InputMultiline;
        public delegate* unmanaged[Cdecl]<float, float, void> Dummy;
        public delegate* unmanaged[Cdecl]<float*, float*, float*, float*, void> WindowRect;
        public delegate* unmanaged[Cdecl]<uint, void> SetHoverCapture;
    }

    /// <summary>KilnUiWheel (kiln_ui.h v2): a radial wheel's definition; the strings are copied by kiln.ui during the call.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct WheelDef
    {
        public uint Size, Flags;
        public NativeStr Title;
        public NativeStr* Items;
        public uint Count, HoldKey;
    }

    /// <summary>The whole kiln.ui v2 table: <see cref="Table"/>'s slots, the three pre-overlay slots Kiln.Ui does not use, then
    /// the v2 ones (is_item_clicked and the radial wheel). Only a kiln.ui whose table reaches the end has it (version 2).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table2
    {
        public Table Base;
        public nint SubscribePreOverlay, SetPreOverlayDemand, AddSwapchainUsage;
        public delegate* unmanaged[Cdecl]<uint, byte> IsItemClicked;
        public delegate* unmanaged[Cdecl]<ulong, WheelDef*, delegate* unmanaged[Cdecl]<int, void*, void>, void*, ulong*, int> WheelOpen;
        public delegate* unmanaged[Cdecl]<ulong, int> WheelClose;
        public delegate* unmanaged[Cdecl]<byte> WheelActive;
    }

    /// <summary>kiln.ui.blocks v1 (kiln_ui_blocks.h, 0.2.0-dev.31): controlled tabs and trees, the last item's edit state, a
    /// text field with Kiln's own flags. A table of its own (kiln.ui does not grow while dev.30 is open).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct BlocksTable
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<NativeStr, uint, byte> BeginTabItemEx;
        public delegate* unmanaged[Cdecl]<byte, uint, void> SetNextItemOpen;
        public delegate* unmanaged[Cdecl]<uint> ItemState;
        public delegate* unmanaged[Cdecl]<NativeStr, byte*, nuint, uint, float, float, byte> InputTextEx;
        /// <summary>Appended in 0.2.0-dev.31.33 (header.size >= 48): the KUI_INPUT_* flags the table understands.</summary>
        public delegate* unmanaged[Cdecl]<uint> InputFlags;
    }

    /// <summary>kiln.ui.blocks v1's first slots (0.2.0-dev.31): a table at least this big has them.</summary>
    internal const uint BlocksV1Size = 40;

    /// <summary>The table has the appended input_flags slot.</summary>
    internal static bool BlocksHasInputFlags => _blocks != null && _blocks->Header.Size >= (uint)sizeof(BlocksTable);

    /// <summary>KilnUiOwnedInput (kiln_ui_input.h, kiln.ui.input v1, 0.2.0-dev.31.13): one owned-input callback's record.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct OwnedInput
    {
        public uint Size, Kind, Source, Vk, Scan, Mods, Controller, End, Time, Flags;
        public float X, Y, ClientWidth, ClientHeight;
        public byte TextInput, Captured, R0, R1;
        public uint R2;
    }

    /// <summary>KilnUiPadState (kiln_ui_input.h, 0.2.0-dev.31.13).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct PadState
    {
        public uint Size, Controller;
        public byte Connected, R0, R1, R2;
        public uint Buttons, Owned, Hidden;
        public float LeftX, LeftY, RightX, RightY, LeftTrigger, RightTrigger;
        public short RawLeftX, RawLeftY, RawRightX, RawRightY;
        public byte RawLeftTrigger, RawRightTrigger, R3, R4;
        public uint Packet;
        public ulong PollMs, Polls;
        public uint R5, R6;
    }

    /// <summary>kiln.ui.input v1 (kiln_ui_input.h, 0.2.0-dev.31.13): input a mod owns from its press to its release, and the
    /// controllers' view. A table of its own next to kiln.ui.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct InputTable
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<ulong, uint, delegate* unmanaged[Cdecl]<OwnedInput*, void*, uint>, void*, ulong*, int> SubscribeOwned;
        public delegate* unmanaged[Cdecl]<ulong, int> Unsubscribe;
        public delegate* unmanaged[Cdecl]<ulong, uint, uint, uint> Disown;
        public delegate* unmanaged[Cdecl]<ulong, uint, uint, byte> Owns;
        public delegate* unmanaged[Cdecl]<uint, PadState*, int> PadStateFn;
    }

    // kiln_ui_input.h's numbers
    public const uint OwnKeys = 1, OwnMouse = 2, OwnPointer = 4, OwnPad = 8;
    public const uint OwnedPress = 1, OwnedRepeat = 2, OwnedRelease = 3, OwnedEnd = 4;
    public const uint OwnedLeaked = 1, OwnTake = 1, OwnPass = 0;

    /// <summary>KilnUiCursor (kiln_ui.h v3).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Cursor
    {
        public uint Size;
        public float X, Y, ScreenX, ScreenY, AvailWidth, AvailHeight, WindowX, WindowY, WindowWidth, WindowHeight;
        public float FontSize, LineHeight, ScrollY, ScrollMaxY;
    }

    /// <summary>KilnUiItem (kiln_ui.h v3).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Item
    {
        public uint Size;
        public float MinX, MinY, MaxX, MaxY;
        public byte Hovered, Active, Focused, Clicked, Visible, Edited, Activated, Deactivated;
    }

    /// <summary>The whole kiln.ui v3 table: <see cref="Table2"/>, then the layout and look slots for full-display screens.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table3
    {
        public Table2 Base;
        public delegate* unmanaged[Cdecl]<float, void> PushFontSize;
        public delegate* unmanaged[Cdecl]<void> PopFontSize;
        public delegate* unmanaged[Cdecl]<NativeStr, float, float, uint, uint, byte> BeginChildEx;
        public delegate* unmanaged[Cdecl]<float, void> SetNextItemWidth;
        public delegate* unmanaged[Cdecl]<Cursor*, void> GetCursor;
        public delegate* unmanaged[Cdecl]<float, float, void> SetCursorPos;
        public delegate* unmanaged[Cdecl]<Item*, void> GetItem;
        public delegate* unmanaged[Cdecl]<NativeStr, byte, uint, float, float, byte> SelectableEx;
        public delegate* unmanaged[Cdecl]<int, void> SetKeyboardFocusHere;
        public delegate* unmanaged[Cdecl]<void> SetItemDefaultFocus;
        public delegate* unmanaged[Cdecl]<uint, float, float, float, float, uint, float, float, void> DrawRectIn;
        public delegate* unmanaged[Cdecl]<uint, float, float, uint, float, float, NativeStr, void> DrawTextIn;
        public delegate* unmanaged[Cdecl]<NativeStr, float, float, float*, float*, void> TextSizeEx;
        public delegate* unmanaged[Cdecl]<uint, uint, void> PushColor;
        public delegate* unmanaged[Cdecl]<uint, void> PopColor;
        public delegate* unmanaged[Cdecl]<uint, float, float, void> PushVar;
        public delegate* unmanaged[Cdecl]<uint, void> PopVar;
        public delegate* unmanaged[Cdecl]<uint, uint, byte> KeyPressed;
        public delegate* unmanaged[Cdecl]<uint> KeyMods;
        public delegate* unmanaged[Cdecl]<float, void> SetScrollHereY;
    }

    /// <summary>KilnUiMenuPage (kiln_ui.h v4): the Kiln page inside the game's main menu.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct MenuPage
    {
        public uint Size;
        public byte Available, State, ErrorPopup, Metrics, OpenedBy;
        public byte R0, R1, R2, R3, R4, R5, R6;
        public ulong UiFrame, OpenedFrame, ShownFrame;
        public float CanvasWidth, CanvasHeight, ViewportX, ViewportY, ViewportWidth, ViewportHeight, PixelsPerUnit;
        public float PadLeft, PadTop, PadRight, PadBottom;
        public float X0, Y0, X1, Y1;
        public uint Reserved2;
    }

    /// <summary>The whole kiln.ui v4 table: <see cref="Table3"/>, then the main-menu page and the font choice.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table4
    {
        public Table3 Base;
        public delegate* unmanaged[Cdecl]<MenuPage*, int> GetMenuPage;
        public delegate* unmanaged[Cdecl]<void> MenuPageDrawn;
        public delegate* unmanaged[Cdecl]<void> MenuPageLeave;
        public delegate* unmanaged[Cdecl]<uint, void> MenuPageHost;
        public delegate* unmanaged[Cdecl]<uint, byte> PushFont;
        public delegate* unmanaged[Cdecl]<void> PopFont;
    }

    /// <summary>KilnUiMenuEntry (kiln_ui.h v6): one entry a mod added to the game's menus.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct MenuEntryInfo
    {
        public uint Size, Menu;
        public ulong Entry;
        public byte* Text;
        public uint TextLength, Flags;
        public int Order;
        public uint Drawn;
    }

    /// <summary>The whole kiln.ui v6 table: <see cref="Table4"/>, the window input records (v5, not used here), then the
    /// mods' entries in the game's menus.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table6
    {
        public Table4 Base;
        public void* SubscribeWindowInput;
        public delegate* unmanaged[Cdecl]<uint, void> MenuShown;
        public delegate* unmanaged[Cdecl]<MenuEntryInfo*, uint, uint> MenuEntries;
        public delegate* unmanaged[Cdecl]<ulong, int> MenuActivate;
    }

    /// <summary>The v6 table with its last slot, menu_scroll (added after the first v6 tables: read it only when the
    /// table's size holds it, <see cref="MenuScrollSlot"/>).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table6Scroll
    {
        public Table6 Base;
        public delegate* unmanaged[Cdecl]<uint> MenuScroll;
    }

    /// <summary>kiln.ui's menu_scroll, or null on a v6 table without it (a mixed install: the rule applies, nothing
    /// scrolls).</summary>
    public static delegate* unmanaged[Cdecl]<uint> MenuScrollSlot
    {
        get
        {
            var t = T6;
            if (t == null || t->Base.Base.Base.Base.Header.Size < (uint)sizeof(Table6Scroll)) return null;
            return ((Table6Scroll*)t)->MenuScroll;
        }
    }

    /// <summary>The kiln.ui v7 table (0.2.0-dev.27): <see cref="Table6Scroll"/>, then subscribe_key_ex (key callbacks
    /// that also get the middle and side mouse buttons and the wheel's notches, <see cref="KeysMouse"/>).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table7
    {
        public Table6Scroll Base;
        public delegate* unmanaged[Cdecl]<ulong, delegate* unmanaged[Cdecl]<Key*, void*, byte>, void*, uint, ulong*, int> SubscribeKeyEx;
    }

    // Additive tail after v7; the window-position/size helpers remain internal to Kiln.Ui.
    [StructLayout(LayoutKind.Sequential)]
    public struct TableConstraints
    {
        public Table7 Base;
        public delegate* unmanaged[Cdecl]<float, float, float, float, void> SetNextWindowSizeConstraints;
    }

    /// <summary>The tail after the size constraints (0.2.0-dev.29.11): menu_footer, Kiln's line in the main menu's footer
    /// (<see cref="MainMenuFooter"/>).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableFooter
    {
        public TableConstraints Base;
        public delegate* unmanaged[Cdecl]<int, uint, void> MenuFooter;
    }

    /// <summary>The tail after menu_footer (0.2.0-dev.29.15): image_load_rgba, an overlay image from pixels (the game's item
    /// icons, <see cref="ItemIcons"/>).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableImageRgba
    {
        public TableFooter Base;
        public delegate* unmanaged[Cdecl]<ulong, byte*, uint, uint, ulong> ImageLoadRgba;
    }

    /// <summary>kiln.ui's image_load_rgba, or null on a table without it (a kiln-ui.dll older than 0.2.0-dev.29.15).</summary>
    public static delegate* unmanaged[Cdecl]<ulong, byte*, uint, uint, ulong> ImageLoadRgbaSlot
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableImageRgba)) return null;
            return ((TableImageRgba*)t)->ImageLoadRgba;
        }
    }

    /// <summary>The tail after image_load_rgba (0.2.0-dev.29.15): screen_target, a factory screen's station entity.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableScreenTarget
    {
        public TableImageRgba Base;
        public delegate* unmanaged[Cdecl]<uint> ScreenTargetFn;
    }

    /// <summary>kiln.ui's screen_target (a factory screen's station entity of the last UI frame, else 0); 0 on an older kiln.ui.
    /// Tests: <see cref="ScreenTargetOverride"/>.</summary>
    public static uint ScreenTarget()
    {
        if (ScreenTargetOverride is { } o) return o();
        var t = T;
        if (t == null || t->Header.Size < (uint)sizeof(TableScreenTarget)) return 0;
        var f = ((TableScreenTarget*)t)->ScreenTargetFn;
        return f == null ? 0 : f();
    }

    internal static Func<uint>? ScreenTargetOverride;

    /// <summary>The tail after screen_target (0.2.0-dev.29.15): image_state, whether an overlay image is drawn yet.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableImageState
    {
        public TableScreenTarget Base;
        public delegate* unmanaged[Cdecl]<ulong, int> ImageStateFn;
    }

    /// <summary>KilnUiThemeDef (kiln_ui.h, 0.2.0-dev.29.16): a theme's definition, copied by theme_create.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct ThemeDef
    {
        public uint Size, Base, RoleMask, VarMask;
        public ulong ColorMask;
        public fixed uint Roles[16];
        public fixed uint Colors[32];
        public fixed float Vars[32];  // [16][2]
        public float Background, Rounding;
        public ulong Font;
    }

    /// <summary>KilnUiLook (kiln_ui.h, 0.2.0-dev.29.16): the player's look.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Look
    {
        public uint Size, Kind;
        public ulong Theme;
        public float Background, Opacity, Scale;
        public uint Reserved;
    }

    /// <summary>KilnUiLookInfo (kiln_ui.h, 0.2.0-dev.29.16): the player's look and a palette.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct LookInfo
    {
        public uint Size, Kind;
        public ulong Theme;
        public float Background, Opacity, Scale;
        public byte GameColors, GameFont, Glyphs, GlyphLanguage;
        public fixed uint Roles[16];
        public uint RoleCount, Reserved2;
    }

    /// <summary>The tail after image_state (0.2.0-dev.29.16): looks, themes and fonts.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableLooks
    {
        public TableImageState Base;
        public delegate* unmanaged[Cdecl]<ulong, ThemeDef*, ulong*, int> ThemeCreate;
        public delegate* unmanaged[Cdecl]<ulong, int> ThemeFree;
        public delegate* unmanaged[Cdecl]<ulong, byte> PushTheme;
        public delegate* unmanaged[Cdecl]<Look*, int> SetLook;
        public delegate* unmanaged[Cdecl]<LookInfo*, int> GetLookInfo;
        public delegate* unmanaged[Cdecl]<ulong, void*, nuint, ulong> FontLoad;
        public delegate* unmanaged[Cdecl]<ulong, void> FontFree;
        public delegate* unmanaged[Cdecl]<ulong, byte> PushFontHandle;
    }

    /// <summary>kiln.ui's looks tail (0.2.0-dev.29.16), or null on a table without all of it (an older kiln-ui.dll). Each
    /// slot is still checked for null by its caller.</summary>
    public static TableLooks* Looks
    {
        get
        {
            if (LooksOverride != null) return LooksOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableLooks)) return null;
            return (TableLooks*)t;
        }
    }

    /// <summary>Tests: a table of the looks tail in place of kiln.ui's.</summary>
    internal static TableLooks* LooksOverride;

    /// <summary>KILN_UI_IMAGE_DRAW_TRIM / FIT (kiln_ui.h image_ex, 0.2.0-dev.29.16).</summary>
    public const uint ImageDrawTrim = 1, ImageDrawFit = 2;

    /// <summary>KilnUiImageDraw (kiln_ui.h, 0.2.0-dev.29.16): how image_ex draws an image.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct ImageDraw
    {
        public uint Size, Flags;
        public float Width, Height, U0, V0, U1, V1;
    }

    /// <summary>The tail after the looks (0.2.0-dev.29.16): image_ex (part of an image, trimmed images) and
    /// image_opaque_rect.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableImageEx
    {
        public TableLooks Base;
        public delegate* unmanaged[Cdecl]<NativeStr, ulong, ImageDraw*, byte> ImageEx;
        public delegate* unmanaged[Cdecl]<ulong, uint*, uint*, uint*, uint*, byte> ImageOpaqueRect;
    }

    /// <summary>kiln.ui's image_ex tail (0.2.0-dev.29.16), or null on a table without it (an older kiln-ui.dll). Each slot
    /// is still checked for null by its caller.</summary>
    public static TableImageEx* ImageEx
    {
        get
        {
            if (ImageExOverride != null) return ImageExOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableImageEx)) return null;
            return (TableImageEx*)t;
        }
    }

    /// <summary>Tests: a table of the image_ex tail in place of kiln.ui's.</summary>
    internal static TableImageEx* ImageExOverride;

    /// <summary>Draws through image_ex; false when this kiln.ui has no image_ex (the caller draws the old way).</summary>
    public static bool DrawImageEx(string? id, ulong image, uint flags, float width, float height, float u0, float v0, float u1,
        float v1, out bool clicked)
    {
        clicked = false;
        var t = ImageEx;
        if (t == null || t->ImageEx == null) return false;
        var d = new ImageDraw
        {
            Size = (uint)sizeof(ImageDraw), Flags = flags, Width = width, Height = height, U0 = u0, V0 = v0, U1 = u1, V1 = v1,
        };
        clicked = t->ImageEx(id is null ? default : Utf8.Of(id), image, &d) != 0;
        return true;
    }

    /// <summary>kiln.ui's image_opaque_rect: the image's opaque bounds in pixels (the whole image when nothing is opaque).
    /// False: no such image, or a kiln.ui without it.</summary>
    public static bool ImageOpaqueRect(ulong image, out uint x, out uint y, out uint width, out uint height)
    {
        x = y = width = height = 0;
        var t = ImageEx;
        if (t == null || t->ImageOpaqueRect == null) return false;
        uint a, b, c, d;
        if (t->ImageOpaqueRect(image, &a, &b, &c, &d) == 0) return false;
        (x, y, width, height) = (a, b, c, d);
        return true;
    }

    /// <summary>KilnUiTexts (kiln_ui.h, 0.2.0-dev.29.16): Kiln's own texts kiln.ui draws, and the language.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Texts
    {
        public uint Size, Count;
        public NativeStr Language;
        public NativeStr* Keys;
        public NativeStr* Values;
    }

    /// <summary>The tail after image_opaque_rect (0.2.0-dev.29.16): set_texts.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableTexts
    {
        public TableImageEx Base;
        public delegate* unmanaged[Cdecl]<Texts*, int> SetTexts;
    }

    /// <summary>kiln.ui's set_texts, or null on a table without it (a kiln-ui.dll older than 0.2.0-dev.29.16). Tests:
    /// <see cref="SetTextsOverride"/>.</summary>
    public static delegate* unmanaged[Cdecl]<Texts*, int> SetTextsSlot
    {
        get
        {
            if (SetTextsOverride != null) return SetTextsOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableTexts)) return null;
            return ((TableTexts*)t)->SetTexts;
        }
    }

    internal static delegate* unmanaged[Cdecl]<Texts*, int> SetTextsOverride;

    /// <summary>KilnUiGraphics (kiln_ui.h, 0.2.0-dev.29.18): the player's graphics settings (graphics_set).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Graphics
    {
        public uint Size, FpsCap, DlssPreset, DlssScale;
        public float CustomScale;
        public fixed float ModeScale[4];
        public uint Readout;
        /// <summary>(phase B) KILN_UI_UPSCALER_* and KILN_UI_AMD_UPSCALER_* (were reserved; 0: the game's own, AMD's auto).</summary>
        public uint Upscaler, AmdUpscaler;
    }

    /// <summary>KilnUiGraphicsStatus (kiln_ui.h, 0.2.0-dev.29.18): what Kiln's graphics tools do now (graphics_status). 248
    /// bytes with phase B's upscaler fields from offset 72; kiln.ui fills them when the size says they are there.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct GraphicsStatus
    {
        public uint Size, Flags, AsideCap, AsideDlss, FpsCap;
        public float RenderedFps, OutputFps, FrameMs;
        public uint OutputWidth, OutputHeight;
        public int DlssQuality;
        public uint DlssPreset, RenderWidth, RenderHeight, DlssOutputWidth, DlssOutputHeight;
        public fixed uint Reserved[2];
        // ---- phase B (KILN_UI_GRAPHICS_STATUS_SIZE_V2): the upscaler behind the game's FSR 3 option ----
        public uint Upscaler, AmdUpscaler, UpscaleRunning, UpscaleReason, UpscaleFlags, AsideUpscale, UpscaleVersion;
        public uint UpscaleRenderWidth, UpscaleRenderHeight, UpscaleOutputWidth, UpscaleOutputHeight;
        public uint Reserved2;
        /// <summary>The reason in English words, UTF-8, NUL-terminated (for logs and tooltips).</summary>
        public fixed byte UpscaleDetail[UpscaleDetailBytes];
    }

    /// <summary>KILN_UI_GRAPHICS_STATUS_SIZE_V1 / _V2: phase A's status, and with phase B's fields.</summary>
    public const uint GraphicsStatusSizeV1 = 72, GraphicsStatusSizeV2 = 248;

    /// <summary>KilnUiGraphicsStatus.upscale_detail's size.</summary>
    public const int UpscaleDetailBytes = 128;

    /// <summary>The tail after set_texts (0.2.0-dev.29.18): graphics_set, graphics_status.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct TableGraphics
    {
        public TableTexts Base;
        public delegate* unmanaged[Cdecl]<Graphics*, int> GraphicsSet;
        public delegate* unmanaged[Cdecl]<GraphicsStatus*, int> GraphicsStatusFn;
    }

    /// <summary>The tail after chat_completion (<see cref="TableChat"/>, bisdat's PR #73, Kiln.Ui's own):
    /// subscribe_pointer_press (0.2.0-dev.30: presses on the game's own UI, used by the core's kiln.ui.inventory). Pinned
    /// here so the offsets cannot drift; Kiln.Ui does not call it.</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct TablePointer
    {
        public TableChat Base;
        public delegate* unmanaged[Cdecl]<ulong, void*, void*, ulong*, int> SubscribePointerPress;
    }

    /// <summary>kiln.ui's graphics tail, or null on a table without it (a kiln-ui.dll older than 0.2.0-dev.29.18). Tests:
    /// <see cref="GraphicsOverride"/>.</summary>
    public static TableGraphics* GraphicsTable
    {
        get
        {
            if (GraphicsOverride != null) return GraphicsOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableGraphics)) return null;
            return (TableGraphics*)t;
        }
    }

    /// <summary>Tests: a table of the graphics tail in place of kiln.ui's.</summary>
    internal static TableGraphics* GraphicsOverride;

    /// <summary>Issue #44: internal completion handoff at kiln.ui offset 1032, after the graphics tail.</summary>
    /// <remarks>Native writes text and the native-chat rectangle on its UI
    /// thread. Only managed Kiln.Ui may use this slot. No game pointers cross
    /// threads. Layout: 44-byte header, 16-byte rect, two 257-byte buffers;
    /// total 576 bytes after 2-byte padding.</remarks>
    [StructLayout(LayoutKind.Sequential)]
    internal struct ChatCompletion
    {
        public uint Size, Operation;
        public uint Focused, Action, Cursor, TextLen, ReplacementLen;
        public uint Suggestions, ListOpen, Field, Revision;
        public float X, Y, Width, Height;
        public fixed byte Text[257];
        public fixed byte Replacement[257];
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct TableChat
    {
        public TableGraphics Base;
        public delegate* unmanaged[Cdecl]<ChatCompletion*, int> ChatCompletion;
    }

    private static delegate* unmanaged[Cdecl]<ChatCompletion*, int> ChatCompletionSlot
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableChat)) return null;
            return ((TableChat*)t)->ChatCompletion;
        }
    }

    /// <summary>Native read: 1 (snapshot). Null when chat is not focused,
    /// disabled, unsupported or the input rectangle could not be validated.</summary>
    internal static ChatCompletion? ChatInput()
    {
        var slot = ChatCompletionSlot;
        if (slot == null) return null;
        var result = new ChatCompletion { Size = (uint)sizeof(ChatCompletion), Operation = 1 };
        return slot(&result) == Ok && result.Focused != 0 ? result : null;
    }

    // Private op 5: native owns ui.chatPad/KILN_CHAT_PAD. Never advertise pad buttons when disabled or unsupported.
    internal static bool ChatPadEnabled()
    {
        var slot = ChatCompletionSlot;
        if (slot == null) return false;
        var result = new ChatCompletion { Size = (uint)sizeof(ChatCompletion), Operation = 5 };
        return slot(&result) == Ok && result.Suggestions != 0;
    }

    // kiln.ui's hover capture (set_hover_capture: while it is non-zero and the pointer is over a Kiln window, presses and
    // the wheel are Kiln's, not the game's) is one value, read by the game window's thread at each press. Two parts make
    // it: the panels beside the game's crafting and inventory screens (PanelHover, from UiEngine.Recount) and the chat
    // panels (Tab completion's list, Ctrl+R's panel, the chat line action popup and the chat line overlay), decided once
    // per frame: each chat panel's Draw only says it is hovered (ChatHover(true)), and UiEngine's frame calls
    // ChatHoverFrameEnd after the last of them, which hands kiln.ui the sum in one call. Until 0.2.0-dev.32.12 completion
    // cleared it at the start of every frame and the line overlay set it again later in the same frame: a press the window
    // thread took in between reached the game, which closed the chat; and the clear dropped the crafting panels' part.
    private static readonly object HoverGate = new();
    private static uint _panelHover;
    private static bool _chatHovered, _chatHoveredThisFrame;

    /// <summary>A chat panel is under the pointer this frame (true); false says nothing (the frame's end decides). Render
    /// thread.</summary>
    internal static void ChatHover(bool hovering)
    {
        if (hovering) _chatHoveredThisFrame = true;
    }

    /// <summary>After the last chat panel of the frame: the chat panels' part of the hover capture is what they said this
    /// frame, handed to kiln.ui with the panels' part. Render thread.</summary>
    internal static void ChatHoverFrameEnd()
    {
        lock (HoverGate)
        {
            _chatHovered = _chatHoveredThisFrame;
            _chatHoveredThisFrame = false;
            SendHover();
        }
    }

    /// <summary>The panels beside the game's screens that take the mouse while it is over them (UiEngine.Recount).</summary>
    internal static void PanelHover(uint panels)
    {
        lock (HoverGate)
        {
            _panelHover = panels;
            SendHover();
        }
    }

    private static void SendHover()
    {
        var t = T;
        if (t != null) t->SetHoverCapture(_panelHover + (_chatHovered ? 1u : 0u));
    }

    // Turning suggestions on names the snapshot (field, revision) they belong to: native refuses a stale one, so a
    // focus loss on the game's UI thread is never undone by this render frame. Turning them off needs no snapshot.
    internal static bool ChatCandidates(bool hasSuggestions, bool active, uint field = 0, uint revision = 0)
    {
        var slot = ChatCompletionSlot;
        if (slot == null) return false;
        var request = new ChatCompletion {
            Size = (uint)sizeof(ChatCompletion), Operation = 2,
            Suggestions = hasSuggestions ? 1u : 0u, ListOpen = active ? 1u : 0u,
            Field = field, Revision = revision,
        };
        return slot(&request) == Ok;
    }

    /// <summary>The key action kiln.ui hands over for Enter (or the pad's A) while a chat line's choices list has the keys
    /// (<see cref="ChatChoices"/>); 3 to 7 are completion's (Tab, Shift+Tab, Up, Down, Esc).</summary>
    internal const uint ChatActionChoose = 15;

    /// <summary>A chat line's choices list (ChatActionPopup) is open in the focused field (<paramref name="field"/>,
    /// <paramref name="revision"/>: its snapshot) and takes Up/Down, Tab, Shift+Tab, Esc and Enter from it; the actions
    /// arrive through <see cref="ChatInput"/>. False: kiln.ui refused (no completion in this game, a stale snapshot): the
    /// list is mouse only. Closing it is <c>ChatCandidates(false, false)</c>.</summary>
    internal static bool ChatChoices(uint field, uint revision)
    {
        var slot = ChatCompletionSlot;
        if (slot == null) return false;
        var request = new ChatCompletion {
            Size = (uint)sizeof(ChatCompletion), Operation = 2, Suggestions = 1, ListOpen = 2, Field = field, Revision = revision,
        };
        return slot(&request) == Ok;
    }

    internal static bool ChatReplace(in ChatCompletion snapshot, string expected, string replacement)
    {
        var slot = ChatCompletionSlot;
        if (slot == null || System.Text.Encoding.UTF8.GetByteCount(expected) > 256 ||
            System.Text.Encoding.UTF8.GetByteCount(replacement) > 256) return false;
        var request = new ChatCompletion {
            Size = (uint)sizeof(ChatCompletion), Operation = 3,
            Field = snapshot.Field, Revision = snapshot.Revision,
        };
        var left = System.Text.Encoding.UTF8.GetBytes(expected);
        var right = System.Text.Encoding.UTF8.GetBytes(replacement);
        request.TextLen = (uint)left.Length;
        request.ReplacementLen = (uint)right.Length;
        for (var i = 0; i < left.Length; ++i) request.Text[i] = left[i];
        for (var i = 0; i < right.Length; ++i) request.Replacement[i] = right[i];
        return slot(&request) == Ok;
    }

    // The chat log panel's ops on this slot (kiln.ui chat_input_probe.cpp, GitHub #44 S4.2): 6 its key binding, 7 its state,
    // next key and the field's snapshot, 8 closed, 9 a line into the field.

    /// <summary>Op 6: the panel's binding (ChatLogKey.Code: code and modifiers; 0 = none: the panel never opens). False:
    /// refused (no Tab completion in this game: the panel needs its field snapshot).</summary>
    internal static bool ChatLogKey(uint code, uint mods)
    {
        var slot = ChatCompletionSlot;
        if (slot == null) return false;
        var request = new ChatCompletion { Size = (uint)sizeof(ChatCompletion), Operation = 6, Action = code, Cursor = mods };
        return slot(&request) == Ok;
    }

    /// <summary>Op 7: the field's snapshot (Focused 0: no field has typing focus) with ListOpen 1 while the panel is open,
    /// Action its next key action (16-28, 0: none) and Suggestions that action's character. Takes nothing from completion's
    /// own actions (op 1's). Null: no such slot, or refused.</summary>
    internal static ChatCompletion? ChatLogRead()
    {
        var slot = ChatCompletionSlot;
        if (slot == null) return null;
        var result = new ChatCompletion { Size = (uint)sizeof(ChatCompletion), Operation = 7 };
        return slot(&result) == Ok ? result : null;
    }

    /// <summary>Op 8: the panel closed: the field's keys are the game's again.</summary>
    internal static bool ChatLogClose()
    {
        var slot = ChatCompletionSlot;
        if (slot == null) return false;
        var request = new ChatCompletion { Size = (uint)sizeof(ChatCompletion), Operation = 8 };
        return slot(&request) == Ok;
    }

    /// <summary>Op 9: the field's text (<paramref name="expected"/>, the snapshot's) replaced with one line of any text (op 3
    /// takes only a command), at the game's next UI frame, under the same revision checks.</summary>
    internal static bool ChatPut(in ChatCompletion snapshot, string expected, string replacement)
    {
        var slot = ChatCompletionSlot;
        if (slot == null || replacement.Length == 0 || System.Text.Encoding.UTF8.GetByteCount(expected) > 256 ||
            System.Text.Encoding.UTF8.GetByteCount(replacement) > 256) return false;
        var request = new ChatCompletion { Size = (uint)sizeof(ChatCompletion), Operation = 9, Field = snapshot.Field, Revision = snapshot.Revision };
        var left = System.Text.Encoding.UTF8.GetBytes(expected);
        var right = System.Text.Encoding.UTF8.GetBytes(replacement);
        request.TextLen = (uint)left.Length;
        request.ReplacementLen = (uint)right.Length;
        for (var i = 0; i < left.Length; ++i) request.Text[i] = left[i];
        for (var i = 0; i < right.Length; ++i) request.Replacement[i] = right[i];
        return slot(&request) == Ok;
    }

    internal static string ChatText(in ChatCompletion snapshot)
    {
        if (snapshot.TextLen > 256) return "";
        // A fixed buffer cannot be used from an unfixed in parameter: copy
        // the blittable value to a local before pinning.
        var copy = snapshot;
        return System.Text.Encoding.UTF8.GetString(copy.Text, (int)copy.TextLen);
    }

    /// <summary>Phase 1c: private read-only reverse-search snapshot.
    /// No pointers to the game's editor or persisted history cross this ABI.
    /// Native layout: twelve uint32, four floats, 257-byte query and
    /// ten UTF-8 match buffers of 1025 bytes (10572 bytes total).</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct ChatSearch
    {
        public uint Size, Operation, Active, Suppressed, Field, Revision;
        public uint QueryLen, Selected, First, Count, Total, Index;
        public float X, Y, Width, Height;
        public fixed byte Query[257];
        public fixed byte Lines[10 * 1025];
    }

    /// <summary>The issue #44 search slot follows subscribe_pointer_press at offset 1048.</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct TableSearch
    {
        public TablePointer Base;
        public delegate* unmanaged[Cdecl]<ChatSearch*, int> ChatSearchFn;
    }

    private static delegate* unmanaged[Cdecl]<ChatSearch*, int> ChatSearchSlot
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableSearch)) return null;
            return ((TableSearch*)t)->ChatSearchFn;
        }
    }

    // Only new managed Kiln.Ui explicitly enables search key interception.
    // Without this handshake (e.g. a partial DLL overlay), Ctrl+R remains native.
    internal static bool ChatSearchEnable()
    {
        var slot = ChatSearchSlot;
        if (slot == null) return false;
        var request = new ChatSearch { Size = (uint)sizeof(ChatSearch), Operation = 3 };
        return slot(&request) == Ok;
    }

    internal static ChatSearch? ChatSearchInput()
    {
        var slot = ChatSearchSlot;
        if (slot == null) return null;
        var value = new ChatSearch { Size = (uint)sizeof(ChatSearch), Operation = 1 };
        return slot(&value) == Ok ? value : null;
    }

    internal static bool ChatSearchSelect(in ChatSearch snapshot, uint index)
    {
        var slot = ChatSearchSlot;
        if (slot == null || snapshot.Active == 0 || index >= snapshot.Total) return false;
        var request = new ChatSearch {
            Size = (uint)sizeof(ChatSearch), Operation = 2,
            // Op 1 returns the result-list generation in Index. Op 2 echoes
            // it in Selected; Index is now the clicked row. Same ABI layout.
            Field = snapshot.Field, Revision = snapshot.Revision,
            Selected = snapshot.Index, Index = index,
        };
        return slot(&request) == Ok;
    }

    /// <summary>What kiln.ui's offline chat says (lane chat-offline): the game said "offline session" a moment ago, and
    /// how many lines wait.</summary>
    internal readonly record struct ChatOfflineState(bool OfflineSession, uint Waiting);

    /// <summary>The offline chat's op 4 on the chat_search slot (kiln.ui's chat_offline.h): whether Kiln.Chat can take a
    /// line now. kiln.ui opens the game's chat offline only while this is true. Null: kiln.ui has no offline chat here
    /// (an older kiln.ui, a game build it was not measured on, or the player switched it off).</summary>
    internal static ChatOfflineState? ChatOfflineReady(bool ready)
    {
        var slot = ChatSearchSlot;
        if (slot == null) return null;
        var io = new ChatSearch { Size = (uint)sizeof(ChatSearch), Operation = 4, Active = ready ? 1u : 0u };
        return slot(&io) == Ok && io.Field == 1 ? new ChatOfflineState(io.Revision == 1, io.Total) : null;
    }

    /// <summary>The offline chat's op 5: the oldest line the player sent in the game's chat of an offline world (the
    /// game itself sends nothing there). False when none waits.</summary>
    internal static bool ChatOfflineTake(out string text)
    {
        text = "";
        var slot = ChatSearchSlot;
        if (slot == null) return false;
        var io = new ChatSearch { Size = (uint)sizeof(ChatSearch), Operation = 5 };
        if (slot(&io) != Ok || io.Count != 1 || io.QueryLen == 0 || io.QueryLen > 1024) return false;
        text = System.Text.Encoding.UTF8.GetString(io.Lines, (int)io.QueryLen);
        return true;
    }

    internal static string ChatSearchQuery(in ChatSearch snapshot)
    {
        if (snapshot.QueryLen > 256) return "";
        var value = snapshot;
        return System.Text.Encoding.UTF8.GetString(value.Query, (int)value.QueryLen);
    }

    internal static string ChatSearchLine(in ChatSearch snapshot, int row)
    {
        if (snapshot.Count > 10 || row < 0 || row >= (int)snapshot.Count) return "";
        var value = snapshot;
        var p = value.Lines + row * 1025;
        var n = 0;
        while (n < 1025 && p[n] != 0) n++;
        return System.Text.Encoding.UTF8.GetString(p, n);
    }

    /// <summary>KilnUiPointer (kiln_ui.h, 0.2.0-dev.30.3): the pointer in the overlay's pixels and the held mouse buttons.</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct Pointer
    {
        public uint Size, Flags;
        public float X, Y;
        public uint Held, Reserved;
    }

    /// <summary>KILN_UI_POINTER_VALID / _DRAGGING, KILN_UI_DRAG_KIND_MAX / _PAYLOAD_MAX (kiln_ui.h, 0.2.0-dev.30.3).</summary>
    public const uint PointerValid = 1, PointerDragging = 2;
    public const int DragKindMax = 32, DragPayloadMax = 4096;

    /// <summary>The tail after chat_search (0.2.0-dev.30.3, GitHub issue 113): pointer, drag_source, drop_target, at
    /// 1056, 1064 and 1072 (the table is 1080 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct TableDrag
    {
        public TableSearch Base;
        public delegate* unmanaged[Cdecl]<Pointer*, byte> PointerFn;
        public delegate* unmanaged[Cdecl]<NativeStr, byte*, nuint, NativeStr, byte> DragSource;
        public delegate* unmanaged[Cdecl]<NativeStr, byte*, nuint, nuint*, byte> DropTarget;
    }

    /// <summary>kiln.ui's pointer and drag and drop tail, or null on a table without it (a kiln-ui.dll older than
    /// 0.2.0-dev.30.3). Each slot is still checked for null by its caller. Tests: <see cref="DragOverride"/>.</summary>
    internal static TableDrag* Drag
    {
        get
        {
            if (DragOverride != null) return DragOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableDrag)) return null;
            return (TableDrag*)t;
        }
    }

    /// <summary>Tests: a table of the pointer tail in place of kiln.ui's.</summary>
    internal static TableDrag* DragOverride;

    /// <summary>KILN_UI_POPUP_* and KILN_UI_POPUPS_MAX (kiln_ui.h, 0.2.0-dev.31.9, GitHub issue 117).</summary>
    public const uint PopupPanel = 1, PopupUnknown = 2, PopupError = 4;
    public const int PopupsMax = 4;

    /// <summary>KilnUiPopups (kiln_ui.h, 0.2.0-dev.31.9): the game's popup panels over its UI in the last completed UI
    /// frame, their rectangles in UI units (the space of a slot's <c>outer_ui</c>).</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct Popups
    {
        public uint Size, Available, Flags, Count;
        public ulong Frame;
        public PopupRect R0, R1, R2, R3;

        public readonly PopupRect Rect(int i) => i switch { 0 => R0, 1 => R1, 2 => R2, _ => R3 };
    }

    [StructLayout(LayoutKind.Sequential)]
    internal struct PopupRect
    {
        public float X, Y, Width, Height;
    }

    /// <summary>The tail after drop_target (0.2.0-dev.31.9, GitHub issue 117): popups at 1080 (the table is 1088 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct TablePopups
    {
        public TableDrag Base;
        public delegate* unmanaged[Cdecl]<Popups*, int> PopupsFn;
    }

    /// <summary>kiln.ui's popups slot, or null on a table without it (a kiln-ui.dll older than 0.2.0-dev.31.9). Tests:
    /// <see cref="PopupsOverride"/>.</summary>
    internal static delegate* unmanaged[Cdecl]<Popups*, int> PopupsSlot
    {
        get
        {
            if (PopupsOverride != null) return PopupsOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TablePopups)) return null;
            return ((TablePopups*)t)->PopupsFn;
        }
    }

    /// <summary>Tests: a popups slot in place of kiln.ui's.</summary>
    internal static delegate* unmanaged[Cdecl]<Popups*, int> PopupsOverride;

    /// <summary>KilnUiWindowState (kiln_ui.h, GitHub issue 149): a window as Dear ImGui has it now, in the overlay's pixels.</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct WindowState
    {
        public uint Size, Flags;
        public float X, Y, Width, Height;
    }

    /// <summary>KILN_UI_WINDOW_STATE_EXISTS / _MOVING / _RESIZING (kiln_ui.h, GitHub issue 149).</summary>
    public const uint WindowExists = 1, WindowMoving = 2, WindowResizing = 4;

    /// <summary>The tail after popups (GitHub issue 149): window_state at 1088 (the table is 1096 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct TableWindowState
    {
        public TablePopups Base;
        public delegate* unmanaged[Cdecl]<NativeStr, WindowState*, byte> WindowStateFn;
    }

    /// <summary>kiln.ui's window_state slot, or null on a table without it (a kiln-ui.dll older than the docking of GitHub
    /// issue 149). Tests: <see cref="WindowStateOverride"/>.</summary>
    internal static delegate* unmanaged[Cdecl]<NativeStr, WindowState*, byte> WindowStateSlot
    {
        get
        {
            if (WindowStateOverride != null) return WindowStateOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableWindowState)) return null;
            return ((TableWindowState*)t)->WindowStateFn;
        }
    }

    /// <summary>Tests: a window_state slot in place of kiln.ui's.</summary>
    internal static delegate* unmanaged[Cdecl]<NativeStr, WindowState*, byte> WindowStateOverride;

    /// <summary>The tail after window_state (0.2.0-dev.32.2): claim_back at 1096 (the table is 1104 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct TableBack
    {
        public TableWindowState Base;
        public delegate* unmanaged[Cdecl]<int> ClaimBackFn;
    }

    /// <summary>kiln.ui's claim_back slot, or null on a table without it (a kiln-ui.dll older than 0.2.0-dev.32.2). Tests:
    /// <see cref="ClaimBackOverride"/>.</summary>
    internal static delegate* unmanaged[Cdecl]<int> ClaimBackSlot
    {
        get
        {
            if (ClaimBackOverride != null) return ClaimBackOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableBack)) return null;
            return ((TableBack*)t)->ClaimBackFn;
        }
    }

    /// <summary>Tests: a claim_back slot in place of kiln.ui's.</summary>
    internal static delegate* unmanaged[Cdecl]<int> ClaimBackOverride;

    /// <summary>The Kiln shell handles Back itself (its Back stack): for 500 ms after this call, while the Kiln menu shows
    /// (the overlay menu, or the Kiln page in the game's main menu), kiln.ui does not take Escape or a controller's B to
    /// close the menu or leave the page. They reach the key subscribers and <see cref="UiDraw.KeyPressed"/>
    /// (<see cref="UiKey.Escape"/>, <see cref="UiKey.GamepadB"/>); the shell closes the menu (<see cref="Ui.MenuOpen"/>
    /// = false) or leaves the page (<see cref="GamePageHost.Leave"/>) itself. Call it in every frame the shell owns Back: the claim
    /// lapses by itself, so a shell that stops drawing never leaves Escape dead. False: kiln.ui has no claim_back (an
    /// older kiln-ui.dll; it then takes Escape as before).</summary>
    internal static bool ClaimBack()
    {
        var f = ClaimBackSlot;
        return f != null && f() == Ok;
    }

    /// <summary>The tail after draw_scope_end (0.2.0-dev.32.28): is_window_hovered at 1128 (the table is 1136 bytes).</summary>
    [StructLayout(LayoutKind.Sequential)]
    internal struct TableWindowHover
    {
        public UiNativeDrawScope.TableDrawScope Base;
        public delegate* unmanaged[Cdecl]<byte> IsWindowHoveredFn;
    }

    /// <summary>kiln.ui's is_window_hovered slot, or null on a table without it (a kiln-ui.dll older than 0.2.0-dev.32.28).
    /// Tests: <see cref="WindowHoveredOverride"/>.</summary>
    internal static delegate* unmanaged[Cdecl]<byte> WindowHoveredSlot
    {
        get
        {
            if (WindowHoveredOverride != null) return WindowHoveredOverride;
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableWindowHover)) return null;
            return ((TableWindowHover*)t)->IsWindowHoveredFn;
        }
    }

    /// <summary>Tests: an is_window_hovered slot in place of kiln.ui's.</summary>
    internal static delegate* unmanaged[Cdecl]<byte> WindowHoveredOverride;

    /// <summary>Whether the window being drawn (inside a child region, that child region) is the one under the pointer, a
    /// child window of its own counting, no other window over it and no open popup (Dear ImGui's IsWindowHovered with
    /// ChildWindows and NoPopupHierarchy; kiln.ui's is_window_hovered; false outside a frame callback). Null when kiln.ui has no
    /// such slot (an older kiln-ui.dll): the caller then goes by the raw pointer, as before the slot.</summary>
    internal static bool? IsWindowHovered()
    {
        var f = WindowHoveredSlot;
        return f == null ? null : f() != 0;
    }

    /// <summary>The window <paramref name="name"/> (its ImGui name; empty: the window being drawn) as ImGui has it now; null
    /// when kiln.ui has no window_state slot, outside a frame, or when ImGui does not know the window.</summary>
    internal static WindowState? ReadWindowState(string name)
    {
        var f = WindowStateSlot;
        if (f == null) return null;
        WindowState s = default;
        s.Size = (uint)sizeof(WindowState);
        return f(Utf8.Of(name), &s) != 0 && (s.Flags & WindowExists) != 0 ? s : null;
    }

    /// <summary>The game's popup panels now (kiln.ui's popups): null when Kiln does not read them (no kiln.ui, an older
    /// one, feature ui.popups off): then nothing is known to cover the game's UI.</summary>
    internal static Popups? ReadPopups()
    {
        var f = PopupsSlot;
        if (f == null) return null;
        Popups p = default;
        p.Size = (uint)sizeof(Popups);
        return f(&p) == 0 && p.Available != 0 ? p : null;
    }

    /// <summary>KILN_UI_GLYPHS_* (kiln_ui.h look_info): the overlay's glyphs of a Chinese, Japanese, Korean or Cyrillic language.</summary>
    public const byte GlyphsLatin = 0, GlyphsLoading = 1, GlyphsReady = 2, GlyphsFailed = 3;

    /// <summary>KILN_UI_IMAGE_WAITING / READY / FAILED (kiln_ui.h image_state).</summary>
    public const int ImageUnknown = 0, ImageWaiting = 1, ImageReady = 2, ImageFailed = 3;

    /// <summary>kiln.ui's image_state of an image (<see cref="ImageUnknown"/>, waiting, ready, failed); ready on a kiln.ui
    /// without it (it draws what it has).</summary>
    public static int ImageState(ulong image)
    {
        var t = T;
        if (t == null || t->Header.Size < (uint)sizeof(TableImageState)) return ImageReady;
        var f = ((TableImageState*)t)->ImageStateFn;
        return f == null ? ImageReady : f(image);
    }

    /// <summary>KILN_UI_FOOTER_SHOWN.</summary>
    public const uint FooterShown = 1;

    /// <summary>kiln.ui's menu_footer, or null on a table without it (a kiln-ui.dll older than 0.2.0-dev.29.11).</summary>
    public static delegate* unmanaged[Cdecl]<int, uint, void> MenuFooterSlot
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(TableFooter)) return null;
            return ((TableFooter*)t)->MenuFooter;
        }
    }

    public static delegate* unmanaged[Cdecl]<float, float, float, float, void> WindowConstraintsSlot
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Size < (uint)(sizeof(Table7) + sizeof(void*))) return null;
            return ((TableConstraints*)t)->SetNextWindowSizeConstraints;
        }
    }

    /// <summary>KILN_UI_KEYS_MOUSE (kiln_ui.h v7).</summary>
    public const uint KeysMouse = 1;
    public const uint KeysPad = 2;  // 0.2.0-dev.30.5: KILN_UI_KEYS_PAD

    /// <summary>kiln.ui's subscribe_key_ex, or null on a table without it (a kiln-ui.dll older than 0.2.0-dev.27).</summary>
    public static delegate* unmanaged[Cdecl]<ulong, delegate* unmanaged[Cdecl]<Key*, void*, byte>, void*, uint, ulong*, int> SubscribeKeyExSlot
    {
        get
        {
            var t = T;
            if (t == null || t->Header.Size < (uint)sizeof(Table7)) return null;
            return ((Table7*)t)->SubscribeKeyEx;
        }
    }

    /// <summary>The key subscription gets mouse presses (kiln.ui v7): key bindings on the mouse can fire.</summary>
    public static bool MouseKeysAvailable { get; private set; }
    /// <summary>kiln.ui hands Kiln.Ui a game controller's buttons (KILN_UI_KEYS_PAD, 0.2.0-dev.30.5).</summary>
    public static bool PadKeysAvailable { get; internal set; }

    /// <summary>KilnCraftMenuApi (kiln_ui.h): kiln.content's crafting-menu extension point.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct CraftMenuTable
    {
        public ServiceHeader Header;
        public delegate* unmanaged[Cdecl]<ulong, void*, void*, ulong*, int> Subscribe;
        public delegate* unmanaged[Cdecl]<ulong, uint, int, NativeStr, uint*, uint, ulong*, int> SetAdd;
        public delegate* unmanaged[Cdecl]<ulong, uint, int, NativeStr, uint*, uint, ulong*, int> TabAdd;
        public delegate* unmanaged[Cdecl]<ulong, int> Remove;
        public delegate* unmanaged[Cdecl]<uint, byte*, nuint, nuint*, int> Describe;
    }

    private static CraftMenuTable* _craft;
    private static bool _craftTried;
    public static CraftMenuTable* Craft
    {
        get
        {
            if (!_craftTried)
            {
                _craftTried = true;
                _craft = Services.Get<CraftMenuTable>("kiln.craftmenu", 1);
            }
            return _craft;
        }
    }

    /// <summary>The table has the later slots (an older kiln.ui ends before them).</summary>
    public static bool HasGameUi
    {
        get
        {
            var t = T;
            if (t == null) return false;
            var end = (nuint)((byte*)&t->SetHoverCapture - (byte*)t) + (nuint)sizeof(void*);
            return t->Header.Size >= end;
        }
    }

    private static Table* _table;
    private static Table2* _table2;
    private static Table3* _table3;
    private static Table4* _table4;
    public static Table* T => _table != null ? _table : (_table = Services.Get<Table>("kiln.ui", 1));

    /// <summary>The v2 table (right clicks, the wheel), or null on a kiln.ui without them.</summary>
    public static Table2* T2 => _table2 != null ? _table2 : (_table2 = Services.Get<Table2>("kiln.ui", 2));

    /// <summary>The v3 table (font sizes, child flags, cursor and item queries, layered drawing, key queries), or null on
    /// an older kiln.ui (version below 3, or a table that ends before the v3 slots).</summary>
    public static Table3* T3 => _table3 != null ? _table3 : (_table3 = Services.Get<Table3>("kiln.ui", 3));

    /// <summary>The v4 table (the main-menu page, the font choice), or null on an older kiln.ui.</summary>
    public static Table4* T4 => _table4 != null ? _table4 : (_table4 = Services.Get<Table4>("kiln.ui", 4));

    /// <summary>The v6 table (mods' entries in the game's menus), or null on an older kiln.ui.</summary>
    public static Table6* T6 => _table6 != null ? _table6 : (_table6 = Services.Get<Table6>("kiln.ui", 6));

    private static Table6* _table6;

    /// <summary>kiln.ui.blocks v1, or null on a Kiln without it (tabs and trees of UI blocks are then off).</summary>
    public static BlocksTable* Blocks
    {
        get
        {
            if (_blocks == null && !_blocksTried)
            {
                _blocksTried = true;
                var t = Services.Get<BlocksTable>("kiln.ui.blocks", 1);
                if (t != null && t->Header.Size >= BlocksV1Size) _blocks = t;
            }
            return _blocks;
        }
    }

    private static BlocksTable* _blocks;
    private static bool _blocksTried;

    /// <summary>kiln.ui.input v1, or null on a Kiln without it (older than 0.2.0-dev.31.13, a dedicated server): owning
    /// key listeners and the controllers' view are then off. Not cached while absent: kiln-ui.dll may publish it after a
    /// mod's first call.</summary>
    public static InputTable* Input
    {
        get
        {
            if (_input != null) return _input;
            var t = Services.Get<InputTable>("kiln.ui.input", 1);
            if (t != null && t->Header.Size >= (uint)sizeof(InputTable)) _input = t;
            return _input;
        }
    }

    private static InputTable* _input;

    /// <summary>Tests: a fake kiln.ui.input (null: look the service up again).</summary>
    internal static void SetInputForTests(InputTable* table) => _input = table;

    /// <summary>Tests: a fake kiln.ui.blocks (null: look the service up again).</summary>
    internal static void SetBlocksForTests(BlocksTable* table)
    {
        _blocks = table;
        _blocksTried = table != null;
    }

    /// <summary>Tests: forgets only the kiln.ui tables read from the backend (T, T2, T3, T4, T6), which the next use reads
    /// again. A fake table a test frees must not stay cached: the next test would read freed memory.</summary>
    internal static void ForgetTables()
    {
        _table = null;
        _table2 = null;
        _table3 = null;
        _table4 = null;
        _table6 = null;
    }

    /// <summary>Forgets the cached tables (tests swap the backend).</summary>
    internal static void ResetForTests()
    {
        ForgetTables();
        _blocks = null;
        _blocksTried = false;
        _input = null;
        LooksOverride = null;
        ImageExOverride = null;
        WindowStateOverride = null;
        ClaimBackOverride = null;
        WindowHoveredOverride = null;
        UiNativeDrawScope.ResetForTests();

        SetTextsOverride = null;
        GraphicsOverride = null;
        MouseKeysAvailable = false;
        PadKeysAvailable = false;
        UiKeyDispatch.ResetForTests();
        lock (HoverGate)
        {
            _panelHover = 0;
            _chatHovered = _chatHoveredThisFrame = false;
        }
    }

    public static bool Available => T != null;
    private static ulong _frameHandle, _keyHandle;
    private static readonly object Lock = new();

    public static bool Subscribe()
    {
        lock (Lock)
        {
            if (T == null) return false;
            if (_frameHandle != 0) return true;
            ulong f = 0, k = 0;
            if (T->SubscribeFrame(0, &OnFrame, null, &f) != Ok) return false;
            // keys and, from kiln.ui v7, the mouse buttons and the wheel (subscribe_key gets keyboard keys only)
            var ex = SubscribeKeyExSlot;
            // and, from 0.2.0-dev.30.5, a game controller's buttons (an older kiln-ui.dll refuses KeysPad: mouse and keys then)
            var pad = ex != null && ex(0, &OnKey, null, KeysMouse | KeysPad, &k) == Ok;
            if (!pad && (ex != null ? ex(0, &OnKey, null, KeysMouse, &k) != Ok : T->SubscribeKey(0, &OnKey, null, &k) != Ok)) return false;
            MouseKeysAvailable = ex != null;
            PadKeysAvailable = pad;
            if (ex == null)
                UiEngine.Log(LogLevel.Warn, "this kiln-ui.dll is older than Kiln.Ui (no subscribe_key_ex): key bindings on the mouse " +
                                            "(Mouse4, Ctrl+WheelUp, ...) register but do not fire, and the Keys page takes keys only");
            _frameHandle = f;
            _keyHandle = k;
            return true;
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void OnFrame(Frame* f, void* user)
    {
        try
        {
            UiEngine.Frame(*f);
        }
        catch (Exception e)
        {
            UiEngine.Log(LogLevel.Error, $"frame: {e}");
        }
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte OnKey(Key* k, void* user)
    {
        try
        {
            return UiEngine.Key(*k) ? (byte)1 : (byte)0;
        }
        catch (Exception e)
        {
            UiEngine.Log(LogLevel.Error, $"key: {e}");
            return 0;
        }
    }

    public static Status? ReadStatus()
    {
        if (T == null) return null;
        Status s = default;
        s.Size = (uint)sizeof(Status);
        return T->Status(&s) == Ok ? s : null;
    }

    // status.error is also the native service's degraded-state surface. An absent
    // device during ordinary startup must never be mistaken for drawing switched off.
    internal static string? DrawingOffReason
    {
        get
        {
            if (ReadStatus() is not { } status) return null;
            var text = ErrorText(status);
            return text.StartsWith("the overlay's drawing is off:", StringComparison.Ordinal) ? text : null;
        }
    }

    public static string KeyName(uint vk)
    {
        if (T == null) return $"Key{vk}";
        var buf = stackalloc byte[64];
        T->KeyName(vk, buf, 64);
        var n = 0;
        while (n < 64 && buf[n] != 0) n++;
        return Encoding.UTF8.GetString(buf, n);
    }

    public static string ErrorText(in Status s)
    {
        fixed (byte* p = s.Error)
        {
            var n = 0;
            while (n < 128 && p[n] != 0) n++;
            return Encoding.UTF8.GetString(p, n);
        }
    }
}

/// <summary>UTF-8 copies of strings for native calls, in pinned per-thread buffers (no allocation per call). A pointer
/// stays valid until 8 more strings were encoded on the same thread.</summary>
internal static unsafe class Utf8
{
    [ThreadStatic] private static byte[][]? _bufs;
    [ThreadStatic] private static int _next;

    public static NativeStr Of(string? s)
    {
        s ??= "";
        _bufs ??= new byte[8][];
        var i = _next++ & 7;
        var max = Encoding.UTF8.GetMaxByteCount(s.Length);
        ref var b = ref _bufs[i];
        if (b == null || b.Length < max) b = GC.AllocateArray<byte>(Math.Max(256, max), pinned: true);
        var n = Encoding.UTF8.GetBytes(s, b);
        fixed (byte* p = b) return new NativeStr { Ptr = p, Len = (nuint)n };  // pinned array: the pointer stays valid
    }
}
