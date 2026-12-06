// SPDX-License-Identifier: MIT
// kiln.ui.widgets v1 (native/core/abi/services/kiln_ui_widgets.h): the game-look widget set (UiDrawWidgets.cs,
// UiWidgetTypes.cs), the members added in 0.2.0-dev.32.9 (Table2: item_slot_look, hint_bar_size) and in 0.2.0-dev.32.23
// (Table3: slider_map, UiSliderScale.cs; show_focus, UiPanelFocus.cs). Layouts mirror the C
// header; Kiln.Ui.Tests' WidgetsTests checks their sizes and offsets.
using System.Runtime.InteropServices;
using System.Text;

#pragma warning disable KILNX033 // binds the experimental surface (UiHint)

namespace Kiln;

internal static unsafe class WidgetsNative
{
    public const string Service = "kiln.ui.widgets";
    public const uint Version = 1;

    // result bits (KILN_UI_W_*)
    public const uint Clicked = 1u << 0, Changed = 1u << 1, Hovered = 1u << 2, Focused = 1u << 3, Active = 1u << 4,
        GestureBegin = 1u << 5, GestureEnd = 1u << 6, Submitted = 1u << 7, Cancelled = 1u << 8;

    // flags in (KILN_UI_W_*)
    public const uint FDisabled = 1u << 0, FError = 1u << 1, FDefaultFocus = 1u << 2, FSelected = 1u << 3, FCompact = 1u << 4,
        FInline = 1u << 5, FNoFindKeys = 1u << 6;

    // KilnUiListState.request / .flags
    public const uint ReqTop = 1, ReqReveal = 2;
    public const uint ListSelectionMoved = 1, ListScrolled = 2, ListAtTop = 4, ListAtBottom = 8, ListFits = 16, ListFocused = 32;

    // KilnUiRow.row_flags
    public const uint RowChevron = 1, RowSmallIcon = 2, RowCaption = 4;

    // KilnUiSlotLook.look (KILN_UI_SLOT_*, 0.2.0-dev.32.9)
    public const uint SlotHovered = 1u << 0, SlotPressed = 1u << 1, SlotFocused = 1u << 2, SlotSelected = 1u << 3, SlotDisabled = 1u << 4;

    // KilnUiWidgetsInput.flags (KILN_UI_INPUT_*) / .device (KILN_UI_DEVICE_*)
    public const uint InputLive = 1, InputPadConnected = 2, InputPointerMoved = 4, InputTextActive = 8;
    public const uint DeviceKeyboard = 0, DeviceGamepad = 1;

    // controller glyph families: KilnUiWidgetsInput.glyphs / .glyph_setting, set_glyphs (KILN_UI_PAD_GLYPHS_*)
    public const uint PadGlyphsAuto = 0, PadGlyphsXbox = 1, PadGlyphsPlayStation = 2, PadGlyphsSwitch = 3;

    // KilnUiWidgetsInput.pad_held (KILN_UI_PAD_*)
    public const uint PadA = 1u << 0, PadB = 1u << 1, PadX = 1u << 2, PadY = 1u << 3, PadLB = 1u << 4, PadRB = 1u << 5,
        PadLT = 1u << 6, PadRT = 1u << 7, PadUp = 1u << 8, PadDown = 1u << 9, PadLeft = 1u << 10, PadRight = 1u << 11,
        PadStart = 1u << 12, PadBack = 1u << 13, PadLStick = 1u << 14, PadRStick = 1u << 15;

    /// <summary>KilnUiWidgetsInput, 88 bytes.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Input
    {
        public uint Size, Device, Glyphs, GlyphSetting, Flags;
        public float LeftTrigger, RightTrigger, RightStickX, RightStickY;
        public uint PadHeld;
        public ulong Frame, DeviceFrame;
        public fixed uint Reserved[8];
    }

    /// <summary>KilnUiWidgetState, 48 bytes.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct State
    {
        public uint Size, Result;
        public float X0, Y0, X1, Y1;
        public uint Id, Flags;
        public fixed uint Reserved[4];
    }

    /// <summary>KilnUiListState, 72 bytes.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct ListState
    {
        public uint Size, Request;
        public int Selected, First, Last, FirstFull, LastFull;
        public uint Count, Flags;
        public float Scroll, ScrollMax, RowHeight;
        public uint* Captions;  // 0.2.0-dev.32.23: the caption rows, ascending (UiScrollList.SetCaptions)
        public uint CaptionCount;
        public fixed uint Reserved[3];
    }

    /// <summary>KilnUiRow, 120 bytes.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Row
    {
        public uint Size, Tone;
        public ulong Icon;
        public NativeStr Title, Subtitle, Trailing, Badge, Error;
        public uint RowFlags;
        public float HeightUnits;
        public fixed uint Reserved[4];
    }

    /// <summary>KilnUiCard, 104 bytes.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Card
    {
        public uint Size, CardFlags;
        public ulong Image;
        public NativeStr Caption, Title, Subtitle, Error;
        public float WidthUnits, HeightUnits;
        public fixed uint Reserved[4];
    }

    /// <summary>KilnUiHint, 40 bytes.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Hint
    {
        public uint Action, Flags;
        public NativeStr Label, Key;
    }

    /// <summary>KilnUiSlotLook, 72 bytes (0.2.0-dev.32.9).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct SlotLook
    {
        public uint Size, Look;
        public float X0, Y0, X1, Y1;
        public ulong Image;
        public uint RarityRgba, Reserved0;
        public NativeStr Corner;
        public fixed uint Reserved[4];
    }

    /// <summary>KilnUiWidgetsApi v1, in the header's order.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table
    {
        public ServiceHeader Header;
        // layout, state, input
        public delegate* unmanaged[Cdecl]<float, float, float, float, void> Place;
        public delegate* unmanaged[Cdecl]<State*, int> GetState;
        public delegate* unmanaged[Cdecl]<Input*, int> GetInput;
        public delegate* unmanaged[Cdecl]<uint, int> SetGlyphs;
        // controls
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, uint, float, uint, NativeStr, uint> Button;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, byte*, uint, NativeStr, uint> Toggle;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, byte*, uint, NativeStr, uint> Check;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, float*, float, float, float, NativeStr, uint, NativeStr, uint> Slider;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, int*, NativeStr*, uint, uint, NativeStr, uint> Dropdown;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, byte*, nuint, NativeStr, uint, NativeStr, uint> TextField;
        public delegate* unmanaged[Cdecl]<NativeStr, byte*, nuint, NativeStr, uint, NativeStr, uint> Search;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr*, uint, int*, uint, NativeStr, uint> Tabs;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, void> Divider;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, uint, uint> ValueRow;
        public delegate* unmanaged[Cdecl]<NativeStr, uint, uint, uint> Badge;
        public delegate* unmanaged[Cdecl]<uint, NativeStr, uint> Hint;
        public delegate* unmanaged[Cdecl]<NativeStr, uint, NativeStr, uint> InfoTip;
        public delegate* unmanaged[Cdecl]<float, float, float, float, void> FocusRing;
        public delegate* unmanaged[Cdecl]<NativeStr, uint, float, float, byte> PanelBegin;
        public delegate* unmanaged[Cdecl]<void> PanelEnd;
        // lists
        public delegate* unmanaged[Cdecl]<NativeStr, uint, float, ListState*, byte> ListBegin;
        public delegate* unmanaged[Cdecl]<ListState*, void> ListEnd;
        public delegate* unmanaged[Cdecl]<NativeStr, Row*, uint, uint> ListRow;
        public delegate* unmanaged[Cdecl]<NativeStr, Card*, uint, uint> CardFn;
        public delegate* unmanaged[Cdecl]<NativeStr, ulong, uint, uint, NativeStr, uint> ItemSlot;
        public delegate* unmanaged[Cdecl]<NativeStr, float, NativeStr, uint, NativeStr, uint> Meter;
        public delegate* unmanaged[Cdecl]<Hint*, uint, int> HintBar;
    }

    /// <summary>KilnUiWidgetsApi with the members added in 0.2.0-dev.32.9 after v1's (a table of an older kiln.ui is
    /// smaller: <see cref="T2"/> is null there).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table2
    {
        public Table V1;
        public delegate* unmanaged[Cdecl]<SlotLook*, void> ItemSlotLook;
        public delegate* unmanaged[Cdecl]<Hint*, uint, float*, float*, void> HintBarSize;
    }

    /// <summary>KilnUiSliderKnot: a place of a mapped slider's track (0..1) and the value it shows.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Knot
    {
        public float At, Value;
    }

    /// <summary>KILN_UI_SLIDER_KNOTS_MAX.</summary>
    public const int KnotsMax = 64;

    /// <summary>KilnUiWidgetsApi with the member added in 0.2.0-dev.32.23 (slider_map) after Table2's (null on an older
    /// kiln.ui: <see cref="T3"/>).</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct Table3
    {
        public Table2 V2;
        public delegate* unmanaged[Cdecl]<NativeStr, NativeStr, float*, Knot*, uint, float, NativeStr, uint, NativeStr, uint> SliderMap;
        public delegate* unmanaged[Cdecl]<void> ShowFocus;
    }

    private static Lazy<nint> _table = new(() => (nint)Services.Get<Table>(Service, Version));
    public static Table* T => (Table*)Volatile.Read(ref _table).Value;
    public static bool Available => T != null;

    /// <summary>The table with item_slot_look and hint_bar_size, or null (no kiln.ui.widgets, or an older one).</summary>
    public static Table2* T2
    {
        get
        {
            var t = T;
            return t != null && t->Header.Size >= (uint)sizeof(Table2) ? (Table2*)t : null;
        }
    }

    /// <summary>The table with slider_map, or null (no kiln.ui.widgets, or one older than 0.2.0-dev.32.23).</summary>
    public static Table3* T3
    {
        get
        {
            var t = T;
            return t != null && t->Header.Size >= (uint)sizeof(Table3) ? (Table3*)t : null;
        }
    }

    internal static void ResetForTests() => Volatile.Write(ref _table, new Lazy<nint>(() => (nint)Services.Get<Table>(Service, Version)));

    // ---- string lists for one call (choices, tab labels, hints): pinned per-thread arenas, valid until the next list ----

    [ThreadStatic] private static byte[]? _bytes;
    [ThreadStatic] private static NativeStr[]? _strs;
    [ThreadStatic] private static Hint[]? _hints;

    private static byte* Arena(int bytes)
    {
        if (_bytes == null || _bytes.Length < bytes) _bytes = GC.AllocateArray<byte>(Math.Max(1024, bytes), pinned: true);
        fixed (byte* p = _bytes) return p;  // pinned array: the pointer stays valid
    }

    /// <summary><paramref name="items"/> as UTF-8 strings for one native call (null items are empty).</summary>
    public static NativeStr* Strings(IReadOnlyList<string> items)
    {
        var n = items.Count;
        if (_strs == null || _strs.Length < n) _strs = GC.AllocateArray<NativeStr>(Math.Max(16, n), pinned: true);
        var total = 0;
        for (var i = 0; i < n; i++) total += Encoding.UTF8.GetByteCount(items[i] ?? "");
        var b = Arena(total);
        var at = 0;
        fixed (NativeStr* s = _strs)
        {
            for (var i = 0; i < n; i++) s[i] = Put(b, ref at, total, items[i]);
            return s;
        }
    }

    /// <summary><paramref name="hints"/> as KilnUiHint for one native call.</summary>
    public static Hint* Hints(IReadOnlyList<UiHint> hints)
    {
        var n = hints.Count;
        if (_hints == null || _hints.Length < n) _hints = GC.AllocateArray<Hint>(Math.Max(8, n), pinned: true);
        var total = 0;
        for (var i = 0; i < n; i++) total += Encoding.UTF8.GetByteCount(hints[i].Label ?? "") + Encoding.UTF8.GetByteCount(hints[i].Key ?? "");
        var b = Arena(total);
        var at = 0;
        fixed (Hint* h = _hints)
        {
            for (var i = 0; i < n; i++)
            {
                var hint = hints[i];
                var label = Put(b, ref at, total, hint.Label);
                var key = Put(b, ref at, total, hint.Key);
                h[i] = new Hint { Action = (uint)hint.Action, Flags = hint.Disabled ? FDisabled : 0, Label = label, Key = key };
            }
            return h;
        }
    }

    /// <summary><paramref name="format"/> when kiln.ui may hand it to snprintf for a slider's value, else "" (kiln.ui then shows
    /// the step's digits): exactly one float conversion (f F e E g G a A; flags "-+ #0"; at most two digits of width and two
    /// of precision; no '*', no length modifier), any "%%", no NUL, under 64 bytes of UTF-8. kiln.ui checks the format too;
    /// this keeps one that is anything else (a mod's config, a player's text) from ever reaching the C runtime: a spec cut
    /// by a NUL ("%5\0") is an invalid format there, a nine-digit width a frame spent padding.</summary>
    public static string SliderFormat(string? format)
    {
        if (string.IsNullOrEmpty(format) || format.Length > 63 || Encoding.UTF8.GetByteCount(format) > 63) return "";
        var conversions = 0;
        for (var i = 0; i < format.Length; i++)
        {
            var c = format[i];
            if (c == '\0') return "";
            if (c != '%') continue;
            if (++i >= format.Length) return "";
            if (format[i] == '%') continue;
            while (i < format.Length && format[i] is '-' or '+' or ' ' or '#' or '0') i++;
            if (!Digits(format, ref i)) return "";
            if (i < format.Length && format[i] == '.')
            {
                i++;
                if (!Digits(format, ref i)) return "";
            }
            if (i >= format.Length || format[i] is not ('f' or 'F' or 'e' or 'E' or 'g' or 'G' or 'a' or 'A')) return "";
            conversions++;
        }
        return conversions == 1 ? format : "";

        // at most two digits
        static bool Digits(string f, ref int i)
        {
            var n = 0;
            while (i < f.Length && char.IsAsciiDigit(f[i])) (i, n) = (i + 1, n + 1);
            return n <= 2;
        }
    }

    private static NativeStr Put(byte* b, ref int at, int total, string? text)
    {
        var len = Encoding.UTF8.GetBytes(text ?? "", new Span<byte>(b + at, total - at));
        var s = new NativeStr { Ptr = b + at, Len = (nuint)len };
        at += len;
        return s;
    }
}
