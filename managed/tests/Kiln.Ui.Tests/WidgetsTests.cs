// SPDX-License-Identifier: MIT
// Kiln.Ui's binding of kiln.ui.widgets v1 (WidgetsNative.cs) against the C header (native/core/abi/services/
// kiln_ui_widgets.h): the table's slots in the header's order with the header's argument and return types, the structs'
// sizes and offsets, the constants; and the UiDraw wrappers (UiDrawWidgets.cs) and UiScrollList over a fake table that
// records what each slot was given and answers what a test scripts. No game, no ImGui.
using System.Globalization;
using System.Numerics;
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Text;
using System.Text.RegularExpressions;
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033

namespace Kiln.WidgetsTests;

[Collection(UiSerial.Name)]
public sealed unsafe partial class WidgetsTests : IDisposable
{
    // ---- the fake kiln.ui.widgets table ----

    private static readonly List<string> Calls = [];
    /// <summary>The result bits the next widget answers.</summary>
    private static uint _answer;
    private static bool? _setBool;
    private static float? _setFloat;
    private static int? _setInt;
    private static string? _type;
    private static int _hintIndex = -1;
    private static byte _panelOpen = 1;
    private static WidgetsNative.ListState* _begun, _ended;
    private static WidgetsNative.ListState _listAnswer;
    private static WidgetsNative.Row _row;
    private static WidgetsNative.Card _card;
    private static WidgetsNative.State _state;
    private static WidgetsNative.Input _input;
    private static WidgetsNative.SlotLook _slotLook;
    private static readonly List<float> Widths = [];

    private static void Log(FormattableString s) { lock (Calls) Calls.Add(FormattableString.Invariant(s)); }

    private static string Text(byte* buf, nuint cap)
    {
        var n = 0;
        while ((nuint)n < cap && buf[n] != 0) n++;
        return Encoding.UTF8.GetString(buf, n);
    }

    private static void Write(byte* buf, nuint cap, string text)
    {
        var bytes = Encoding.UTF8.GetBytes(text);
        var n = Math.Min(bytes.Length, (int)cap - 1);
        bytes.AsSpan(0, n).CopyTo(new Span<byte>(buf, n));
        buf[n] = 0;
    }

    private static string Join(NativeStr* list, uint count)
    {
        var parts = new string[count];
        for (var i = 0; i < count; i++) parts[i] = list[i].ToString();
        return string.Join(",", parts);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Place(float x0, float y0, float x1, float y1) => Log($"place {x0} {y0} {x1} {y1}");

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetState(WidgetsNative.State* s)
    {
        if (s->Size < (uint)sizeof(WidgetsNative.State)) return 1;
        *s = _state;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int GetInput(WidgetsNative.Input* i)
    {
        if (i->Size < (uint)sizeof(WidgetsNative.Input)) return 1;
        *i = _input;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int SetGlyphs(uint family)
    {
        Log($"glyphs {family}");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Button(NativeStr id, NativeStr label, uint kind, float width, uint flags, NativeStr error)
    {
        Log($"button {id}|{label}|{kind}|{width}|{flags}|{error}");
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Toggle(NativeStr id, NativeStr label, byte* v, uint flags, NativeStr error)
    {
        Log($"toggle {id}|{label}|{*v}|{flags}|{error}");
        if (_setBool is { } b) *v = b ? (byte)1 : (byte)0;
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Check(NativeStr id, NativeStr label, byte* v, uint flags, NativeStr error)
    {
        Log($"check {id}|{label}|{*v}|{flags}|{error}");
        if (_setBool is { } b) *v = b ? (byte)1 : (byte)0;
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Slider(NativeStr id, NativeStr label, float* v, float min, float max, float step, NativeStr format, uint flags,
        NativeStr error)
    {
        Log($"slider {id}|{label}|{*v}|{min}|{max}|{step}|{format}|{flags}|{error}");
        if (_setFloat is { } f) *v = f;
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Dropdown(NativeStr id, NativeStr label, int* index, NativeStr* choices, uint count, uint flags, NativeStr error)
    {
        Log($"dropdown {id}|{label}|{*index}|{Join(choices, count)}|{count}|{flags}|{error}");
        if (_setInt is { } i) *index = i;
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint TextField(NativeStr id, NativeStr label, byte* buf, nuint cap, NativeStr placeholder, uint flags, NativeStr error)
    {
        Log($"text {id}|{label}|{Text(buf, cap)}|{cap}|{placeholder}|{flags}|{error}");
        if (_type is { } t) Write(buf, cap, t);
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Search(NativeStr id, byte* buf, nuint cap, NativeStr placeholder, uint flags, NativeStr error)
    {
        Log($"search {id}|{Text(buf, cap)}|{cap}|{placeholder}|{flags}|{error}");
        if (_type is { } t) Write(buf, cap, t);
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Tabs(NativeStr id, NativeStr* labels, uint count, int* selected, uint flags, NativeStr error)
    {
        Log($"tabs {id}|{Join(labels, count)}|{*selected}|{flags}|{error}");
        if (_setInt is { } i) *selected = i;
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Divider(NativeStr caption, NativeStr trailing) => Log($"divider {caption}|{trailing}");

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint ValueRow(NativeStr key, NativeStr value, uint flags)
    {
        Log($"value {key}|{value}|{flags}");
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Badge(NativeStr text, uint tone, uint flags)
    {
        Log($"badge {text}|{tone}|{flags}");
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Hint(uint action, NativeStr label)
    {
        Log($"hint {action}|{label}");
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint InfoTip(NativeStr text, uint flags, NativeStr error)
    {
        Log($"tip {text}|{flags}|{error}");
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void FocusRing(float x0, float y0, float x1, float y1) => Log($"ring {x0} {y0} {x1} {y1}");

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte PanelBegin(NativeStr id, uint style, float w, float h)
    {
        Log($"panel {id}|{style}|{w}|{h}");
        return _panelOpen;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PanelEnd() => Log($"panel_end");

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte ListBegin(NativeStr id, uint count, float units, WidgetsNative.ListState* s)
    {
        Log($"list {id}|{count}|{units}|{s->Size}|{s->Request}|{s->Selected}");
        _begun = s;
        if (count == 0) return 0;
        var selected = s->Selected;
        *s = _listAnswer;
        s->Size = (uint)sizeof(WidgetsNative.ListState);
        s->Request = 0;  // cleared by list_begin
        s->Count = count;
        if (s->Selected == -2) s->Selected = selected;  // -2: keep the caller's
        return 1;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void ListEnd(WidgetsNative.ListState* s)
    {
        Log($"list_end");
        _ended = s;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint ListRow(NativeStr id, WidgetsNative.Row* row, uint flags)
    {
        Log($"row {id}|{flags}");
        _row = *row;
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Card(NativeStr id, WidgetsNative.Card* card, uint flags)
    {
        Log($"card {id}|{flags}");
        _card = *card;
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint ItemSlot(NativeStr id, ulong image, uint rarity, uint flags, NativeStr error)
    {
        Log($"slot {id}|{image}|{rarity:x8}|{flags}|{error}");
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint Meter(NativeStr id, float fraction, NativeStr label, uint flags, NativeStr error)
    {
        Log($"meter {id}|{fraction}|{label}|{flags}|{error}");
        return _answer;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int HintBar(WidgetsNative.Hint* hints, uint count)
    {
        var parts = new string[count];
        for (var i = 0; i < count; i++) parts[i] = $"{hints[i].Action}:{hints[i].Flags}:{hints[i].Label}:{hints[i].Key}";
        Log($"hints {string.Join(",", parts)}");
        return _hintIndex;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void ItemSlotLook(WidgetsNative.SlotLook* look)
    {
        _slotLook = *look;
        Log($"slot_look {look->X0} {look->Y0} {look->X1} {look->Y1}|{look->Image}|{look->RarityRgba:x8}|{look->Look}|{look->Corner}");
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void HintBarSize(WidgetsNative.Hint* hints, uint count, float* w, float* h)
    {
        var parts = new string[count];
        for (var i = 0; i < count; i++) parts[i] = $"{hints[i].Action}:{hints[i].Label}";
        Log($"hints_size {string.Join(",", parts)}");
        *w = count * 100 + 0.5f;
        *h = 30;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void NextWidth(float w) => Widths.Add(w);

    // quiet slots (no log): what a frame costs the wrappers themselves
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint QuietButton(NativeStr id, NativeStr label, uint kind, float width, uint flags, NativeStr error) => _answer;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint QuietToggle(NativeStr id, NativeStr label, byte* v, uint flags, NativeStr error) => _answer;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint QuietSlider(NativeStr id, NativeStr label, float* v, float min, float max, float step, NativeStr format, uint flags,
        NativeStr error) => _answer;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint QuietDropdown(NativeStr id, NativeStr label, int* index, NativeStr* choices, uint count, uint flags, NativeStr error) =>
        _answer;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint QuietText(NativeStr id, NativeStr label, byte* buf, nuint cap, NativeStr placeholder, uint flags, NativeStr error) =>
        _answer;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint QuietSearch(NativeStr id, byte* buf, nuint cap, NativeStr placeholder, uint flags, NativeStr error) => _answer;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint QuietTabs(NativeStr id, NativeStr* labels, uint count, int* selected, uint flags, NativeStr error) => _answer;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint QuietRow(NativeStr id, WidgetsNative.Row* row, uint flags) => _answer;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int QuietHints(WidgetsNative.Hint* hints, uint count) => -1;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void QuietWidth(float w) { }

    private readonly IKilnBackend _previous;
    private readonly WidgetsNative.Table* _table;  // a Table2: v1 and the members added in 0.2.0-dev.32.9
    private readonly UiDraw _ui = new();

    public WidgetsTests()
    {
        _previous = Backend.Current;
        FakeUiTable.Install();
        FakeUiTable.Table->Base.SetNextItemWidth = &NextWidth;
        _table = (WidgetsNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(WidgetsNative.Table2));
        _table->Header = new ServiceHeader { Size = (uint)sizeof(WidgetsNative.Table2), Version = 1 };
        _table->Place = &Place;
        _table->GetState = &GetState;
        _table->GetInput = &GetInput;
        _table->SetGlyphs = &SetGlyphs;
        _table->Button = &Button;
        _table->Toggle = &Toggle;
        _table->Check = &Check;
        _table->Slider = &Slider;
        _table->Dropdown = &Dropdown;
        _table->TextField = &TextField;
        _table->Search = &Search;
        _table->Tabs = &Tabs;
        _table->Divider = &Divider;
        _table->ValueRow = &ValueRow;
        _table->Badge = &Badge;
        _table->Hint = &Hint;
        _table->InfoTip = &InfoTip;
        _table->FocusRing = &FocusRing;
        _table->PanelBegin = &PanelBegin;
        _table->PanelEnd = &PanelEnd;
        _table->ListBegin = &ListBegin;
        _table->ListEnd = &ListEnd;
        _table->ListRow = &ListRow;
        _table->CardFn = &Card;
        _table->ItemSlot = &ItemSlot;
        _table->Meter = &Meter;
        _table->HintBar = &HintBar;
        ((WidgetsNative.Table2*)_table)->ItemSlotLook = &ItemSlotLook;
        ((WidgetsNative.Table2*)_table)->HintBarSize = &HintBarSize;
        FakeUiTable.Other[WidgetsNative.Service] = (nint)_table;
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        lock (Calls) Calls.Clear();
        Widths.Clear();
        _answer = 0;
        _setBool = null;
        _setFloat = null;
        _setInt = null;
        _type = null;
        _hintIndex = -1;
        _panelOpen = 1;
        _begun = _ended = null;
        _listAnswer = default;
        _row = default;
        _card = default;
        _state = default;
        _input = default;
        _slotLook = default;
    }

    public void Dispose()
    {
        Backend.Current = _previous;
        UiNative.ResetForTests();
        ThemeNative.ResetForTests();
        WidgetsNative.ResetForTests();
        FakeUiTable.Free();
        NativeMemory.Free(_table);
    }

    private static string Last
    {
        get
        {
            lock (Calls) return Calls[^1];
        }
    }

    // ---- the binding against the header ----

    private static readonly string Header = File.ReadAllText(Path.Combine(RepoRoot(), "native", "core", "abi", "services", "kiln_ui_widgets.h"));

    private static string RepoRoot([CallerFilePath] string source = "")
    {
        var d = Path.GetDirectoryName(source);
        while (d is not null && !File.Exists(Path.Combine(d, "VERSION"))) d = Path.GetDirectoryName(d);
        return d ?? throw new InvalidOperationException("no repository above " + source);
    }

    private static string Code => CommentRegex().Replace(Header, " ");

    [GeneratedRegex(@"/\*.*?\*/", RegexOptions.Singleline)]
    private static partial Regex CommentRegex();

    [GeneratedRegex(@"(\w+)\s*\(KILN_CALL\*\s*(\w+)\)\s*\(([^)]*)\)\s*;")]
    private static partial Regex SlotRegex();

    [GeneratedRegex(@"static_assert\(sizeof\((\w+)\) == (\d+)")]
    private static partial Regex SizeRegex();

    [GeneratedRegex(@"\b(KILN_UI_\w+) = (\d+)u?( << (\d+))?")]
    private static partial Regex ConstantRegex();

    // the C# name of each slot where it is not the C name in Pascal case
    private static readonly Dictionary<string, string> SlotNames = new()
    {
        ["state"] = "GetState", ["input"] = "GetInput", ["card"] = "CardFn",
    };

    private static string Pascal(string snake) =>
        string.Concat(snake.Split('_', StringSplitOptions.RemoveEmptyEntries).Select(p => char.ToUpperInvariant(p[0]) + p[1..].ToLowerInvariant()));

    private static readonly Dictionary<string, Type> CTypes = new()
    {
        ["void"] = typeof(void), ["KilnResult"] = typeof(int), ["uint32_t"] = typeof(uint), ["int32_t"] = typeof(int),
        ["bool"] = typeof(byte), ["float"] = typeof(float), ["KilnStr"] = typeof(NativeStr), ["KilnHandle"] = typeof(ulong),
        ["size_t"] = typeof(nuint), ["char"] = typeof(byte),
        ["KilnUiWidgetState"] = typeof(WidgetsNative.State), ["KilnUiWidgetsInput"] = typeof(WidgetsNative.Input),
        ["KilnUiListState"] = typeof(WidgetsNative.ListState), ["KilnUiRow"] = typeof(WidgetsNative.Row),
        ["KilnUiCard"] = typeof(WidgetsNative.Card), ["KilnUiHint"] = typeof(WidgetsNative.Hint),
        ["KilnUiSlotLook"] = typeof(WidgetsNative.SlotLook), ["KilnUiSliderKnot"] = typeof(WidgetsNative.Knot),
    };

    private static Type CType(string decl)
    {
        var t = decl.Replace("const ", "", StringComparison.Ordinal).Trim();
        var pointer = t.EndsWith('*');
        var b = CTypes[t.TrimEnd('*').Trim()];
        return pointer ? b.MakePointerType() : b;
    }

    [Fact]
    public void The_table_has_the_headers_slots_in_its_order_with_its_argument_and_return_types()
    {
        var api = Code[Code.IndexOf("typedef struct KilnUiWidgetsApi", StringComparison.Ordinal)..];
        var slots = SlotRegex().Matches(api).Select(m => (Return: m.Groups[1].Value, Name: m.Groups[2].Value, Args: m.Groups[3].Value)).ToList();
        Assert.Equal(31, slots.Count);  // v1's 27 (Table), the two added in 0.2.0-dev.32.9 (Table2), slider_map and show_focus in 0.2.0-dev.32.24 (Table3)
        var fields = typeof(WidgetsNative.Table).GetFields(BindingFlags.Public | BindingFlags.Instance)
            .Where(f => f.Name != nameof(WidgetsNative.Table.Header))
            .OrderBy(f => (long)Marshal.OffsetOf<WidgetsNative.Table>(f.Name))
            .Concat(typeof(WidgetsNative.Table2).GetFields(BindingFlags.Public | BindingFlags.Instance)
                .Where(f => f.Name != nameof(WidgetsNative.Table2.V1))
                .OrderBy(f => (long)Marshal.OffsetOf<WidgetsNative.Table2>(f.Name)))
            .Concat(typeof(WidgetsNative.Table3).GetFields(BindingFlags.Public | BindingFlags.Instance)
                .Where(f => f.Name != nameof(WidgetsNative.Table3.V2))
                .OrderBy(f => (long)Marshal.OffsetOf<WidgetsNative.Table3>(f.Name))).ToList();
        Assert.Equal(slots.Select(s => SlotNames.GetValueOrDefault(s.Name, Pascal(s.Name))), fields.Select(f => f.Name));
        Assert.Equal(sizeof(ServiceHeader) + 27 * sizeof(nint), sizeof(WidgetsNative.Table));
        Assert.Equal(sizeof(ServiceHeader) + 29 * sizeof(nint), sizeof(WidgetsNative.Table2));
        Assert.Equal(sizeof(ServiceHeader) + slots.Count * sizeof(nint), sizeof(WidgetsNative.Table3));
        Assert.Equal(sizeof(WidgetsNative.Table2), (int)Marshal.OffsetOf<WidgetsNative.Table3>(nameof(WidgetsNative.Table3.SliderMap)));
        Assert.Equal(sizeof(WidgetsNative.Table), (int)Marshal.OffsetOf<WidgetsNative.Table2>(nameof(WidgetsNative.Table2.ItemSlotLook)));
        for (var i = 0; i < slots.Count; i++)
        {
            var (ret, name, args) = slots[i];
            var fp = fields[i].FieldType;
            Assert.True(fp.IsFunctionPointer && fp.IsUnmanagedFunctionPointer, name);
            Assert.Equal(CType(ret), fp.GetFunctionPointerReturnType());
            var want = args.Trim() == "void" ? [] : args.Split(',').Select(a =>
            {
                var p = a.Trim();
                return CType(p[..p.LastIndexOfAny([' ', '*'])] + (p[p.LastIndexOfAny([' ', '*'])] == '*' ? "*" : ""));
            }).ToArray();
            Assert.True(want.SequenceEqual(fp.GetFunctionPointerParameterTypes()),
                $"{name}: header ({string.Join(", ", want.Select(t => t.Name))}), binding ({string.Join(", ", fp.GetFunctionPointerParameterTypes().Select(t => t.Name))})");
        }
    }

    [Fact]
    public void The_structs_have_the_headers_sizes_and_offsets()
    {
        var sizes = SizeRegex().Matches(Header).ToDictionary(m => m.Groups[1].Value, m => int.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture));
        Assert.Equal(8, sizes.Count);
        foreach (var (c, n) in sizes) Assert.True(Marshal.SizeOf(CTypes[c]) == n, $"{c}: {Marshal.SizeOf(CTypes[c])} bytes, header {n}");
        Assert.Equal(88, sizeof(WidgetsNative.Input));
        Assert.Equal(48, sizeof(WidgetsNative.State));
        Assert.Equal(72, sizeof(WidgetsNative.ListState));
        Assert.Equal(120, sizeof(WidgetsNative.Row));
        Assert.Equal(104, sizeof(WidgetsNative.Card));
        Assert.Equal(40, sizeof(WidgetsNative.Hint));
        Assert.Equal(72, sizeof(WidgetsNative.SlotLook));
        static int At<T>(string f) where T : struct => (int)Marshal.OffsetOf<T>(f);
        Assert.Equal(8, At<WidgetsNative.SlotLook>(nameof(WidgetsNative.SlotLook.X0)));
        Assert.Equal(24, At<WidgetsNative.SlotLook>(nameof(WidgetsNative.SlotLook.Image)));
        Assert.Equal(32, At<WidgetsNative.SlotLook>(nameof(WidgetsNative.SlotLook.RarityRgba)));
        Assert.Equal(40, At<WidgetsNative.SlotLook>(nameof(WidgetsNative.SlotLook.Corner)));
        Assert.Equal(56, At<WidgetsNative.SlotLook>(nameof(WidgetsNative.SlotLook.Reserved)));
        Assert.Equal(36, At<WidgetsNative.Input>(nameof(WidgetsNative.Input.PadHeld)));
        Assert.Equal(40, At<WidgetsNative.Input>(nameof(WidgetsNative.Input.Frame)));
        Assert.Equal(48, At<WidgetsNative.Input>(nameof(WidgetsNative.Input.DeviceFrame)));
        Assert.Equal(8, At<WidgetsNative.State>(nameof(WidgetsNative.State.X0)));
        Assert.Equal(24, At<WidgetsNative.State>(nameof(WidgetsNative.State.Id)));
        Assert.Equal(8, At<WidgetsNative.ListState>(nameof(WidgetsNative.ListState.Selected)));
        Assert.Equal(28, At<WidgetsNative.ListState>(nameof(WidgetsNative.ListState.Count)));
        Assert.Equal(36, At<WidgetsNative.ListState>(nameof(WidgetsNative.ListState.Scroll)));
        Assert.Equal(44, At<WidgetsNative.ListState>(nameof(WidgetsNative.ListState.RowHeight)));
        Assert.Equal(48, At<WidgetsNative.ListState>(nameof(WidgetsNative.ListState.Captions)));
        Assert.Equal(56, At<WidgetsNative.ListState>(nameof(WidgetsNative.ListState.CaptionCount)));
        Assert.Equal(8, sizeof(WidgetsNative.Knot));
        Assert.Equal(8, At<WidgetsNative.Row>(nameof(WidgetsNative.Row.Icon)));
        Assert.Equal(16, At<WidgetsNative.Row>(nameof(WidgetsNative.Row.Title)));
        Assert.Equal(80, At<WidgetsNative.Row>(nameof(WidgetsNative.Row.Error)));
        Assert.Equal(96, At<WidgetsNative.Row>(nameof(WidgetsNative.Row.RowFlags)));
        Assert.Equal(100, At<WidgetsNative.Row>(nameof(WidgetsNative.Row.HeightUnits)));
        Assert.Equal(8, At<WidgetsNative.Card>(nameof(WidgetsNative.Card.Image)));
        Assert.Equal(16, At<WidgetsNative.Card>(nameof(WidgetsNative.Card.Caption)));
        Assert.Equal(64, At<WidgetsNative.Card>(nameof(WidgetsNative.Card.Error)));
        Assert.Equal(80, At<WidgetsNative.Card>(nameof(WidgetsNative.Card.WidthUnits)));
        Assert.Equal(84, At<WidgetsNative.Card>(nameof(WidgetsNative.Card.HeightUnits)));
        Assert.Equal(8, At<WidgetsNative.Hint>(nameof(WidgetsNative.Hint.Label)));
        Assert.Equal(24, At<WidgetsNative.Hint>(nameof(WidgetsNative.Hint.Key)));
    }

    private static Dictionary<string, uint> Constants() =>
        ConstantRegex().Matches(Code).ToDictionary(m => m.Groups[1].Value,
            m => m.Groups[3].Success ? uint.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture) << int.Parse(m.Groups[4].Value, CultureInfo.InvariantCulture)
                                     : uint.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture));

    private static void SameAs<TEnum>(Dictionary<string, uint> c, string prefix, Dictionary<string, string>? aliases = null, params string[] skip)
        where TEnum : struct, Enum
    {
        var header = c.Where(kv => kv.Key.StartsWith(prefix, StringComparison.Ordinal) && !skip.Contains(kv.Key[prefix.Length..]))
            .ToDictionary(kv => kv.Key[prefix.Length..], kv => kv.Value);
        var managed = Enum.GetValues<TEnum>().ToDictionary(v => v.ToString(), v => (uint)Convert.ToUInt64(v, CultureInfo.InvariantCulture));
        Assert.Equal(header.Count, managed.Count);
        foreach (var (name, value) in header)
        {
            var m = aliases?.GetValueOrDefault(name) ?? Pascal(name);
            Assert.True(managed.TryGetValue(m, out var v) && v == value, $"{prefix}{name} = {value}: {typeof(TEnum).Name}.{m}");
        }
    }

    // the WidgetsNative constant for each header constant prefix + name: managedPrefix + the name in Pascal case, or as given
    private static void SameConsts(Dictionary<string, uint> c, string prefix, string managedPrefix, params string[] names)
    {
        foreach (var entry in names)
        {
            var (name, managed) = entry.Split('=') is [var n, var m] ? (n, m) : (entry, managedPrefix + Pascal(entry));
            Assert.True(c.ContainsKey(prefix + name), prefix + name + " is not in the header");
            var field = typeof(WidgetsNative).GetField(managed, BindingFlags.Public | BindingFlags.Static);
            Assert.True(field != null, managed);
            Assert.Equal(c[prefix + name], (uint)field.GetValue(null)!);
        }
    }

    [Fact]
    public void The_enums_and_constants_have_the_headers_values()
    {
        var c = Constants();
        string[] results = ["CLICKED", "CHANGED", "HOVERED", "FOCUSED", "ACTIVE", "GESTURE_BEGIN", "GESTURE_END", "SUBMITTED", "CANCELLED"];
        string[] flags = ["DISABLED", "ERROR", "DEFAULT_FOCUS", "SELECTED", "COMPACT", "INLINE", "NO_FIND_KEYS"];
        Assert.Equal(results.Length + flags.Length, c.Keys.Count(k => k.StartsWith("KILN_UI_W_", StringComparison.Ordinal)));
        foreach (var r in results) Assert.Equal(c["KILN_UI_W_" + r], (uint)Enum.Parse<UiWidgetResult>(Pascal(r)));
        Assert.Equal(results.Length, Enum.GetValues<UiWidgetResult>().Length - 1);
        SameConsts(c, "KILN_UI_W_", "F", flags);
        SameConsts(c, "KILN_UI_W_", "", results);
        SameAs<UiButtonKind>(c, "KILN_UI_BUTTON_");
        SameAs<UiTone>(c, "KILN_UI_TONE_");
        SameAs<UiPanelStyle>(c, "KILN_UI_PANEL_");
        SameAs<UiHintAction>(c, "KILN_UI_HINT_", new() { ["PREV"] = "Previous", ["LT"] = "LeftTrigger", ["RT"] = "RightTrigger" }, "COUNT");
        Assert.Equal(c["KILN_UI_HINT_COUNT"], (uint)Enum.GetValues<UiHintAction>().Length);
        SameAs<UiInputDevice>(c, "KILN_UI_DEVICE_", new() { ["KEYBOARD"] = "KeyboardMouse" });
        SameAs<UiGlyphFamily>(c, "KILN_UI_PAD_GLYPHS_", new() { ["PLAYSTATION"] = "PlayStation" });
        SameConsts(c, "KILN_UI_PAD_GLYPHS_", "PadGlyphs", "AUTO", "XBOX", "PLAYSTATION=PadGlyphsPlayStation", "SWITCH");
        SameConsts(c, "KILN_UI_LIST_REQ_", "Req", "TOP", "REVEAL");
        SameConsts(c, "KILN_UI_LIST_", "List", "SELECTION_MOVED", "SCROLLED", "AT_TOP", "AT_BOTTOM", "FITS", "FOCUSED");
        SameConsts(c, "KILN_UI_ROW_", "Row", "CHEVRON", "SMALL_ICON");
        SameConsts(c, "KILN_UI_SLOT_", "Slot", "HOVERED", "PRESSED", "FOCUSED", "SELECTED", "DISABLED");
        Assert.Equal(5, c.Keys.Count(k => k.StartsWith("KILN_UI_SLOT_", StringComparison.Ordinal)));
        SameConsts(c, "KILN_UI_INPUT_", "Input", "LIVE", "PAD_CONNECTED", "POINTER_MOVED", "TEXT_ACTIVE");
        SameConsts(c, "KILN_UI_PAD_", "Pad", "A", "B", "X", "Y", "LB=PadLB", "RB=PadRB", "LT=PadLT", "RT=PadRT", "UP", "DOWN", "LEFT", "RIGHT",
            "START", "BACK", "LSTICK=PadLStick", "RSTICK=PadRStick");
        Assert.Equal(16, c.Keys.Count(IsPadBit));
        Assert.Equal(6, c.Keys.Count(k => k.StartsWith("KILN_UI_LIST_", StringComparison.Ordinal) && !k.StartsWith("KILN_UI_LIST_REQ_", StringComparison.Ordinal)));
        Assert.Equal(4, c.Keys.Count(k => k.StartsWith("KILN_UI_INPUT_", StringComparison.Ordinal)));
        Assert.Equal(WidgetsNative.DeviceGamepad, c["KILN_UI_DEVICE_GAMEPAD"]);
    }

    // KILN_UI_PAD_* are the pad_held bits; KILN_UI_PAD_GLYPHS_* the controller glyph families
    private static bool IsPadBit(string name) =>
        name.StartsWith("KILN_UI_PAD_", StringComparison.Ordinal) && !name.StartsWith("KILN_UI_PAD_GLYPHS_", StringComparison.Ordinal);

    [Fact]
    public void Every_KILN_UI_PAD_bit_becomes_its_PadButtons_member()
    {
        var c = Constants();
        var pads = c.Where(kv => IsPadBit(kv.Key)).ToList();
        Assert.Equal(16, pads.Count);
        var all = PadButtons.None;
        foreach (var (name, bit) in pads)
        {
            var b = UiWidgets.Pad(bit);
            Assert.True(b != PadButtons.None && ((uint)b & ((uint)b - 1)) == 0, name);  // exactly one button
            Assert.True((all & b) == 0, name + " twice");
            all |= b;
        }
        Assert.Equal(PadButtons.A | PadButtons.B | PadButtons.Y | PadButtons.LT, UiWidgets.Pad(c["KILN_UI_PAD_A"] | c["KILN_UI_PAD_B"] | c["KILN_UI_PAD_Y"] | c["KILN_UI_PAD_LT"]));
    }

    // ---- the wrappers ----

    [Fact]
    public void ActionButton_passes_the_id_the_shown_label_the_kind_the_width_and_the_error_and_answers_a_click()
    {
        Assert.False(_ui.ActionButton("Remove##mod42", UiButtonKind.Destructive, new() { Width = -1, Error = "In use" }));
        Assert.Equal("button Remove##mod42|Remove|2|-1|2|In use", Last);
        _answer = WidgetsNative.Hovered | WidgetsNative.Focused;
        Assert.False(_ui.ActionButton("Install"));
        Assert.Equal("button Install|Install|0|0|0|", Last);
        _answer = WidgetsNative.Clicked;
        Assert.True(_ui.ActionButton("Undo", UiButtonKind.Secondary, new() { Disabled = true, DefaultFocus = true, Compact = true }));
        Assert.Equal("button Undo|Undo|1|0|21|", Last);  // DISABLED | DEFAULT_FOCUS | COMPACT
    }

    [Fact]
    public void The_options_become_the_headers_flags()
    {
        Assert.Equal(0u, default(UiWidgetOptions).Flags);
        Assert.Equal(WidgetsNative.FDisabled, new UiWidgetOptions { Disabled = true }.Flags);
        Assert.Equal(WidgetsNative.FError, new UiWidgetOptions { Invalid = true }.Flags);
        Assert.Equal(WidgetsNative.FError, new UiWidgetOptions { Error = "x" }.Flags);
        Assert.Equal(0u, new UiWidgetOptions { Error = "" }.Flags);
        Assert.Equal(WidgetsNative.FSelected | WidgetsNative.FNoFindKeys, new UiWidgetOptions { Selected = true, NoFindKeys = true }.Flags);
    }

    [Fact]
    public void Toggle_and_CheckOption_write_back_the_value_and_answer_a_change()
    {
        var on = false;
        _setBool = true;
        _answer = WidgetsNative.Changed;
        Assert.True(_ui.Toggle("Sounds", ref on));
        Assert.True(on);
        Assert.Equal("toggle Sounds|Sounds|0|0|", Last);
        _setBool = null;
        _answer = WidgetsNative.Hovered;
        Assert.False(_ui.Toggle("##music", ref on));
        Assert.True(on);
        // only an id: the state's word in the player's language (kiln.ui's own fallback is English)
        Assert.Equal($"toggle ##music|{KilnText.T("widgets.on")}|1|0|", Last);
        Assert.Equal("On", KilnText.T("widgets.on"));
        var off = false;
        _ui.Toggle("", ref off);
        Assert.Equal($"toggle |{KilnText.T("widgets.off")}|0|0|", Last);
        Assert.Equal("Off", KilnText.T("widgets.off"));
        _setBool = false;
        _answer = WidgetsNative.Changed;
        Assert.True(_ui.CheckOption("Show ids", ref on, new() { Error = "No" }));
        Assert.False(on);
        Assert.Equal("check Show ids|Show ids|1|2|No", Last);
    }

    [Fact]
    public void ValueSlider_passes_range_step_and_format_and_writes_back_the_value()
    {
        var v = 0.5f;
        _setFloat = 0.75f;
        _answer = WidgetsNative.Changed | WidgetsNative.GestureBegin;
        Assert.True(_ui.ValueSlider("Volume##ui", ref v, 0, 1, 0.05f, "%.0f %%"));
        Assert.Equal(0.75f, v);
        Assert.Equal("slider Volume##ui|Volume|0.5|0|1|0.05|%.0f %%|0|", Last);
        _setFloat = null;
        _answer = 0;
        Assert.False(_ui.ValueSlider("Range", ref v, 1, 100));
        Assert.Equal(0.75f, v);
        Assert.Equal("slider Range|Range|0.75|1|100|0||0|", Last);
    }

    [Theory]
    [InlineData("%.0f m")]
    [InlineData("%.1f%%")]
    [InlineData("%% %-+ #08.2f")]
    [InlineData("%g")]
    [InlineData("%.0f м")]
    [InlineData("x %e x")]
    [InlineData("%A")]
    public void ValueSlider_passes_a_format_with_one_float_conversion(string format)
    {
        var v = 1f;
        _ui.ValueSlider("S", ref v, 0, 2, 0, format);
        Assert.Equal($"slider S|S|1|0|2|0|{format}|0|", Last);
    }

    // kiln.ui's snprintf must never see anything but one float conversion: no %s, %d, %n, %p, '*', a second conversion,
    // a spec cut by a NUL ("%5\0": the C runtime would get "%5"), or a width / precision long enough to stall a frame
    [Theory]
    [InlineData("%s")]
    [InlineData("%d")]
    [InlineData("%n")]
    [InlineData("%p %f")]
    [InlineData("%*f")]
    [InlineData("%.*f")]
    [InlineData("%f %f")]
    [InlineData("100%")]
    [InlineData("%")]
    [InlineData("%%")]
    [InlineData("no conversion")]
    [InlineData("%5\0")]
    [InlineData("%\0f")]
    [InlineData("%.2f\0%s")]
    [InlineData("%999999999f")]
    [InlineData("%.100f")]
    [InlineData("%lf")]
    [InlineData("%Lf")]
    public void ValueSlider_drops_any_other_format_for_the_steps_digits(string format)
    {
        var v = 1f;
        _ui.ValueSlider("S", ref v, 0, 2, 0, format);
        Assert.Equal("slider S|S|1|0|2|0||0|", Last);
    }

    [Fact]
    public void ValueSlider_drops_a_format_kiln_ui_could_not_hold()
    {
        var v = 1f;
        var words = "%.0f " + new string('m', 58);  // 63 bytes: kiln.ui's limit is under 64
        _ui.ValueSlider("S", ref v, 0, 2, 0, words);
        Assert.Contains($"|{words}|", Last, StringComparison.Ordinal);
        _ui.ValueSlider("S", ref v, 0, 2, 0, words + "m");
        Assert.Equal("slider S|S|1|0|2|0||0|", Last);
        _ui.ValueSlider("S", ref v, 0, 2, 0, "%.0f " + new string('ж', 29));  // 5 + 58 bytes
        Assert.DoesNotContain("|0||0|", Last, StringComparison.Ordinal);
        _ui.ValueSlider("S", ref v, 0, 2, 0, "%.0f " + new string('ж', 30));  // 65 bytes
        Assert.Equal("slider S|S|1|0|2|0||0|", Last);
    }

    [Fact]
    public void Dropdown_and_TabStrip_hand_over_every_choice_and_write_back_the_index()
    {
        string[] choices = ["Auto", "Xbox", "PlayStation", "Switch", "Ünïcödé 中文"];
        var i = 1;
        _setInt = 4;
        _answer = WidgetsNative.Changed;
        Assert.True(_ui.Dropdown("Glyphs", ref i, choices));
        Assert.Equal(4, i);
        Assert.Equal("dropdown Glyphs|Glyphs|1|Auto,Xbox,PlayStation,Switch,Ünïcödé 中文|5|0|", Last);
        var many = Enumerable.Range(0, 300).Select(n => "choice " + n).ToArray();
        _setInt = null;
        _answer = 0;
        Assert.False(_ui.Dropdown("Many", ref i, many));
        Assert.Equal(4, i);
        Assert.EndsWith("choice 298,choice 299|300|0|", Last, StringComparison.Ordinal);
        var tab = 0;
        _setInt = 2;
        _answer = WidgetsNative.Changed;
        Assert.True(_ui.TabStrip("state", ["All", "On", "Off"], ref tab, new() { Error = "e" }));
        Assert.Equal(2, tab);
        Assert.Equal("tabs state|All,On,Off|0|2|e", Last);
    }

    [Fact]
    public void TextBox_edits_the_text_only_on_a_change_and_never_writes_back_a_text_it_could_not_hold()
    {
        var name = "Ember";
        _type = "Embervale";
        _answer = WidgetsNative.Changed;
        Assert.True(_ui.TextBox("Name##world", ref name, "Type a name", 16, new() { Error = "Taken" }));
        Assert.Equal("Embervale", name);
        Assert.Equal("text Name##world|Name|Ember|17|Type a name|2|Taken", Last);
        _type = "ignored";
        _answer = WidgetsNative.Submitted;  // Enter alone changes nothing
        Assert.False(_ui.TextBox("Name##world", ref name));
        Assert.Equal("Embervale", name);
        var tooLong = new string('x', 40);
        _type = "short";
        _answer = WidgetsNative.Changed;
        Assert.False(_ui.TextBox("Short", ref tooLong, "", 8));
        Assert.Equal(new string('x', 40), tooLong);
        Assert.Equal("text Short|Short|xxxxxxxx|9||1|", Last);  // shown cut, disabled
    }

    [Fact]
    public void SearchField_clears_through_the_X_and_keeps_a_long_term_whole()
    {
        var term = "forge";
        _type = "";
        _answer = WidgetsNative.Changed;
        Assert.True(_ui.SearchField("##find", ref term, "Search mods", new() { NoFindKeys = true }));
        Assert.Equal("", term);
        Assert.Equal("search ##find|forge|257|Search mods|64|", Last);
        var longTerm = new string('a', 300);
        _type = null;
        _answer = WidgetsNative.Changed;
        Assert.True(_ui.SearchField("##find", ref longTerm));
        Assert.Equal(new string('a', 300), longTerm);
        Assert.Contains("|301||0|", Last, StringComparison.Ordinal);
    }

    [Fact]
    public void The_passive_widgets_pass_their_texts_and_answer_their_bits()
    {
        _ui.SectionDivider("INSTALLATION", "3 files");
        Assert.Equal("divider INSTALLATION|3 files", Last);
        _ui.SectionDivider("");
        Assert.Equal("divider |", Last);
        _answer = WidgetsNative.Hovered;
        Assert.Equal(UiWidgetResult.Hovered, _ui.ValueRow("Version", "1.4.2"));
        Assert.Equal("value Version|1.4.2|0", Last);
        Assert.Equal(UiWidgetResult.Hovered, _ui.StateBadge("Needs restart", UiTone.Warn));
        Assert.Equal("badge Needs restart|3|0", Last);
        _answer = WidgetsNative.Focused;
        Assert.Equal(UiWidgetResult.Focused, _ui.InfoTip("Applies at once"));
        Assert.Equal("tip Applies at once|0|", Last);
        Assert.Equal(UiWidgetResult.Focused, _ui.InfoLine("The game restarts", new() { Error = "x" }));
        Assert.Equal("tip The game restarts|34|x", Last);  // INLINE | ERROR
        _answer = 0;
        Assert.Equal(UiWidgetResult.None, _ui.Meter("load", 1.7f, "3 / 6"));
        Assert.Equal("meter load|1|3 / 6|0|", Last);
        _ui.Meter("nan", float.NaN);
        Assert.Equal("meter nan|0||0|", Last);
        _ui.FocusRing(1, 2, 3, 4);
        Assert.Equal("ring 1 2 3 4", Last);
        _ui.PlaceNextWidget(10, 20, 30, 40);
        Assert.Equal("place 10 20 30 40", Last);
    }

    [Fact]
    public void KeyHint_and_HintBar_answer_the_mouse_click()
    {
        _answer = WidgetsNative.Clicked;
        Assert.True(_ui.KeyHint(UiHintAction.Back, "Back"));
        Assert.Equal("hint 1|Back", Last);
        _hintIndex = 1;
        Assert.Equal(1, _ui.HintBar([new(UiHintAction.Confirm, "Select"), new(UiHintAction.Alt, "Settings", "S", Disabled: true)]));
        Assert.Equal("hints 0:0:Select:,2:1:Settings:S", Last);
        _hintIndex = 7;  // not one of them
        Assert.Equal(-1, _ui.HintBar([new(UiHintAction.Confirm, "Select")]));
        _hintIndex = 0;
        Assert.Equal(-1, _ui.HintBar([]));
        Assert.Equal("hints ", Last);  // still kiln.ui's call: it takes a PlaceNextWidget meant for the bar
    }

    [Fact]
    public void MeasureHintBar_answers_the_size_kiln_ui_draws_the_hints_with()
    {
        Assert.Equal((200.5f, 30f), _ui.MeasureHintBar([new(UiHintAction.Previous, ""), new(UiHintAction.Next, "Tabs")]));
        Assert.Equal("hints_size 4:,5:Tabs", Last);
        Assert.Equal((0f, 0f), _ui.MeasureHintBar([]));  // nothing to measure: no call
        Assert.Equal("hints_size 4:,5:Tabs", Last);
        Assert.Throws<ArgumentNullException>(() => _ui.MeasureHintBar(null!));
    }

    [Fact]
    public void UiKit_ItemSlot_draws_item_slot_look_with_the_areas_state()
    {
        var k = new UiKit().Begin(_ui);
        var image = new UiImage { Handle = 0xBEEF, Width = 64, Height = 64 };
        UiItem item = new(10, 20, 64, 74, Hovered: true, Active: true, Focused: true, false, true, false, false, false);
        k.NavVisible = false;
        Assert.True(k.ItemSlot(10, 20, 64, 74, image, true, item, new Color(0x9b, 0x59, 0xd0), "1.2k"));
        Assert.Equal("slot_look 10 20 64 74|48879|9b59d0ff|11|1.2k", Last);  // hovered | pressed | selected: no focus outline
        Assert.Equal((uint)sizeof(WidgetsNative.SlotLook), _slotLook.Size);
        k.NavVisible = true;
        Assert.True(k.ItemSlot(10, 20, 64, 74, null, false, item with { Active = false }, disabled: true));
        Assert.Equal("slot_look 10 20 64 74|0|00000000|21|", Last);  // hovered | focused | disabled
        Assert.True(k.ItemSlot(0, 0, 47, 47, null, false, default));
        Assert.Equal("slot_look 0 0 47 47|0|00000000|0|", Last);
        // no input of its own: nothing laid out, no widget behind it
        Assert.DoesNotContain(Calls, c => c.StartsWith("place", StringComparison.Ordinal) || c.StartsWith("slot ", StringComparison.Ordinal));
    }

    [Fact]
    public void An_older_kiln_ui_widgets_without_the_new_members_draws_and_measures_nothing()
    {
        _table->Header.Size = (uint)sizeof(WidgetsNative.Table);  // v1's 27 members (0.2.0-dev.32.2 to 32.8)
        Assert.True(UiWidgets.Available);
        Assert.Equal((0f, 0f), _ui.MeasureHintBar([new(UiHintAction.Confirm, "OK")]));
        Assert.False(new UiKit().Begin(_ui).ItemSlot(0, 0, 54, 54, null, false, default));
        Assert.Empty(Calls);
    }

    [Fact]
    public void BeginGamePanel_answers_whether_to_draw_and_EndGamePanel_closes_it()
    {
        Assert.True(_ui.BeginGamePanel("detail", UiPanelStyle.Framed, 600, -40));
        Assert.Equal("panel detail|1|600|-40", Last);
        _ui.EndGamePanel();
        Assert.Equal("panel_end", Last);
        _panelOpen = 0;
        Assert.False(_ui.BeginGamePanel("hidden", UiPanelStyle.Book));
    }

    [Fact]
    public void ListRow_and_Card_fill_the_headers_structs()
    {
        _answer = WidgetsNative.Clicked;
        Assert.True(_ui.ListRow("m3", new UiRowContent
        {
            Title = "Busy Hands", Subtitle = "frostdev · Kiln", Trailing = "0.2.9", Badge = "On", Tone = UiTone.Ok, Chevron = true,
            Height = 60,
        }, new() { Selected = true, Error = "Failed to load" }));
        Assert.Equal("row m3|10", Last);  // SELECTED | ERROR
        Assert.Equal((uint)sizeof(WidgetsNative.Row), _row.Size);
        Assert.Equal(1u, _row.Tone);
        Assert.Equal(0ul, _row.Icon);
        Assert.Equal("Busy Hands", _row.Title.ToString());
        Assert.Equal("frostdev · Kiln", _row.Subtitle.ToString());
        Assert.Equal("0.2.9", _row.Trailing.ToString());
        Assert.Equal("On", _row.Badge.ToString());
        Assert.Equal("Failed to load", _row.Error.ToString());
        Assert.Equal(WidgetsNative.RowChevron, _row.RowFlags);
        Assert.Equal(60f, _row.HeightUnits);
        _answer = 0;
        Assert.False(_ui.ListRow("empty", default));
        Assert.Equal("", _row.Title.ToString());
        Assert.Equal(0u, _row.RowFlags);

        _answer = WidgetsNative.Clicked;
        Assert.True(_ui.Card("world", new UiCardContent { Caption = "WORLD", Title = "Embervale", Subtitle = "Day 41", Height = 120 },
            new() { Width = 300 }));
        Assert.Equal("card world|0", Last);
        Assert.Equal((uint)sizeof(WidgetsNative.Card), _card.Size);
        Assert.Equal("WORLD", _card.Caption.ToString());
        Assert.Equal("Embervale", _card.Title.ToString());
        Assert.Equal("Day 41", _card.Subtitle.ToString());
        Assert.Equal(300f, _card.WidthUnits);
        Assert.Equal(120f, _card.HeightUnits);
        Assert.Equal(0ul, _card.Image);
    }

    [Fact]
    public void ItemSlotTile_passes_the_image_handle_and_the_rarity_colour()
    {
        var image = new UiImage { Handle = 0xBEEF, Width = 64, Height = 64 };
        _answer = WidgetsNative.Clicked;
        Assert.True(_ui.ItemSlotTile("slot0", image, new Color(0x9b, 0x59, 0xd0)));
        Assert.Equal("slot slot0|48879|9b59d0ff|0|", Last);
        _answer = 0;
        Assert.False(_ui.ItemSlotTile("slot1", null, null, new() { Selected = true }));
        Assert.Equal("slot slot1|0|00000000|8|", Last);
    }

    [Fact]
    public void Width_in_UI_units_becomes_the_next_items_width_in_pixels()
    {
        var on = false;
        _ui.Toggle("A", ref on);
        Assert.Empty(Widths);  // 0: the widget's own
        _ui.Toggle("A", ref on, new() { Width = 200 });
        Assert.Equal(new[] { 200f }, Widths);  // no kiln.ui.theme here: scale 1
        Widths.Clear();
        var term = "";
        _ui.SearchField("##f", ref term, "", new() { Width = -5 });
        var w = Assert.Single(Widths);
        Assert.True(w < 0 && w > -1e-30f, "negative: the whole width available");
        Assert.True(float.IsNormal(w), "-FLT_MIN, not a subnormal a flush-to-zero thread reads as 0 (the widget's own width)");
        Widths.Clear();
        _ui.ActionButton("B", options: new() { Width = 250 });
        Assert.Empty(Widths);  // a button takes width_units itself
        Assert.Equal("button B|B|0|250|0|", Last);
    }

    // a framed window of the game look (kiln.ui.chrome) drawn with "Match the game's UI scale" off at Windows 150 %
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint ChromeBegin(NativeStr name, ChromeNative.Window* w) => ChromeNative.Visible;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void ChromeEnd() { }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static float ChromeScale() => 1.5f;

    [Fact]
    public void Widths_in_a_framed_window_are_at_its_scale_where_it_is_not_the_games()
    {
        // kiln.ui.widgets draws a framed window's widgets at the window's scale (window_skin.h unit_in_window, 0.2.0-dev.32.17):
        // a width in units becomes that many pixels at it there, at the game's outside (no kiln.ui.theme here: 1)
        var chrome = (ChromeNative.Table*)NativeMemory.AllocZeroed((nuint)sizeof(ChromeNative.Table));
        chrome->Header = new ServiceHeader { Size = (uint)sizeof(ChromeNative.Table), Version = 1 };
        chrome->Begin = &ChromeBegin;
        chrome->End = &ChromeEnd;
        chrome->ScaleHere = &ChromeScale;
        FakeUiTable.Other[ChromeNative.Service] = (nint)chrome;
        UiWindowChrome.ResetForTests();
        try
        {
            var on = false;
            Assert.True(UiWindowChrome.Begin("Creative###creative", "Creative", 0, titleRow: true, closeButton: true, 1, out _));
            _ui.Toggle("A", ref on, new() { Width = 200 });
            UiWindowChrome.End();
            _ui.Toggle("A", ref on, new() { Width = 200 });
            Assert.Equal(new[] { 300f, 200f }, Widths);
        }
        finally
        {
            FakeUiTable.Other.Remove(ChromeNative.Service);
            UiWindowChrome.ResetForTests();
            NativeMemory.Free(chrome);
        }
    }

    [Fact]
    public void The_wrappers_allocate_nothing_per_frame()
    {
        _table->Button = &QuietButton;
        _table->Toggle = &QuietToggle;
        _table->Check = &QuietToggle;
        _table->Slider = &QuietSlider;
        _table->Dropdown = &QuietDropdown;
        _table->TextField = &QuietText;
        _table->Search = &QuietSearch;
        _table->Tabs = &QuietTabs;
        _table->ListRow = &QuietRow;
        _table->HintBar = &QuietHints;
        FakeUiTable.Table->Base.SetNextItemWidth = &QuietWidth;
        string[] choices = ["Auto", "Xbox", "PlayStation"];
        UiHint[] hints = [new(UiHintAction.Confirm, "Select"), new(UiHintAction.Back, "Back", "Esc")];
        var row = new UiRowContent { Title = "Busy Hands", Subtitle = "frostdev · Kiln", Trailing = "0.2.9", Badge = "On", Tone = UiTone.Ok };
        var name = "Ember";
        var term = "forge";
        var on = true;
        var f = 0.5f;
        var i = 0;
        var tab = 1;
        void Frame()
        {
            _ui.ActionButton("Remove##mod42", UiButtonKind.Destructive, new() { Width = -1 });
            _ui.Toggle("##sound", ref on);
            _ui.Toggle("Music##m", ref on, new() { Width = 200 });
            _ui.CheckOption("Show ids##dev", ref on);
            _ui.ValueSlider("Volume##ui", ref f, 0, 1, 0.05f, "%.0f %%");
            _ui.Dropdown("Glyphs##g", ref i, choices);
            _ui.TextBox("Name##world", ref name, "Type a name", 64);
            _ui.SearchField("##find", ref term, "Search mods");
            _ui.TabStrip("state##t", choices, ref tab);
            _ui.ListRow("m3", row, new() { Selected = true });
            _ui.HintBar(hints);
        }
        for (var n = 0; n < 50; n++) Frame();  // buffers sized, code compiled
        var before = GC.GetAllocatedBytesForCurrentThread();
        for (var n = 0; n < 200; n++) Frame();
        Assert.Equal(0, GC.GetAllocatedBytesForCurrentThread() - before);
    }

    [Fact]
    public void LastWidget_reads_the_state_slot()
    {
        _state = new WidgetsNative.State
        {
            Size = (uint)sizeof(WidgetsNative.State), Result = WidgetsNative.Changed | WidgetsNative.GestureEnd | WidgetsNative.Focused,
            X0 = 10, Y0 = 20, X1 = 110, Y1 = 67, Id = 0xABCD,
        };
        var s = _ui.LastWidget;
        Assert.Equal(new UiWidgetState(UiWidgetResult.Changed | UiWidgetResult.GestureEnd | UiWidgetResult.Focused, 10, 20, 110, 67, 0xABCD), s);
        Assert.True(s.Changed && s.GestureEnd && s.Focused);
        Assert.False(s.Clicked || s.GestureBegin || s.Hovered || s.Active || s.Submitted || s.Cancelled);
        Assert.Equal(100, s.Width);
        Assert.Equal(47, s.Height);
    }

    [Fact]
    public void UiScrollList_keeps_one_pinned_state_through_begin_and_end_and_reads_what_kiln_ui_wrote()
    {
        var list = new UiScrollList();
        Assert.Equal(-1, list.Selected);
        Assert.Equal(0, list.Visible.Count);
        list.End();  // never begun: nothing
        Assert.Empty(Calls);

        list.Selected = 5;
        list.ScrollToTop();
        list.Reveal();
        _listAnswer = new WidgetsNative.ListState
        {
            Selected = 11, First = 11, Last = 18, FirstFull = 12, LastFull = 17, Scroll = 902, ScrollMax = 3000, RowHeight = 82,
            Flags = WidgetsNative.ListSelectionMoved | WidgetsNative.ListScrolled | WidgetsNative.ListFocused,
        };
        Assert.True(list.Begin(_ui, "mods", 46, 82));
        Assert.Equal("list mods|46|82|72|3|5", Last);  // the size, both requests and the selection went in
        var rows = new List<int>();
        foreach (var i in list.Visible) rows.Add(i);
        Assert.Equal(Enumerable.Range(11, 8), rows);
        Assert.Equal(11, list.Visible.First);
        Assert.Equal(18, list.Visible.Last);
        Assert.Equal(6, list.FullyVisible.Count);
        Assert.True(list.Visible.Contains(18) && !list.Visible.Contains(19) && !list.Visible.Contains(10));
        Assert.Equal(11, list.Selected);
        Assert.Equal(46, list.Count);
        Assert.True(list.SelectionMoved && list.Scrolled && list.Focused);
        Assert.False(list.AtTop || list.AtBottom || list.Fits);
        Assert.Equal(902f, list.Scroll);
        Assert.Equal(3000f, list.ScrollMax);
        Assert.Equal(82f, list.RowHeight);
        list.End();
        Assert.Equal("list_end", Last);
        Assert.True(_begun == _ended && _begun == list.Native, "list_begin and list_end get the same state");
        var n = Calls.Count;
        list.End();  // a second End: nothing
        Assert.Equal(n, Calls.Count);

        Assert.False(list.Begin(_ui, "mods", 0, 82));  // nothing to draw
        list.End();
        Assert.Equal("list mods|0|82|72|0|11", Last);
    }

    [Fact]
    public void An_empty_range_visits_nothing()
    {
        var e = new UiListRange(-1, -1);
        foreach (var _ in e) Assert.Fail("visited a row of an empty range");
        Assert.Equal(0, e.Count);
        Assert.False(e.Contains(-1));
        Assert.Equal((-1, -1), (new UiListRange(5, 3).First, new UiListRange(5, 3).Last));
        var one = new List<int>();
        foreach (var i in new UiListRange(0, 0)) one.Add(i);
        Assert.Equal(new[] { 0 }, one);
    }

    [Fact]
    public void Input_maps_the_snapshot_and_answers_the_defaults_without_it()
    {
        _input = new WidgetsNative.Input
        {
            Size = (uint)sizeof(WidgetsNative.Input), Device = WidgetsNative.DeviceGamepad, Glyphs = 2, GlyphSetting = 0,
            Flags = WidgetsNative.InputLive | WidgetsNative.InputPadConnected | WidgetsNative.InputTextActive,
            LeftTrigger = 0.25f, RightTrigger = 1, RightStickX = -0.5f, RightStickY = 0.75f,
            PadHeld = WidgetsNative.PadA | WidgetsNative.PadRB | WidgetsNative.PadDown, Frame = 900, DeviceFrame = 880,
        };
        var i = UiWidgets.Input;
        Assert.Equal(new UiWidgetInput(UiInputDevice.Gamepad, UiGlyphFamily.PlayStation, UiGlyphFamily.Auto, true, true, false, true,
            0.25f, 1, new Vector2(-0.5f, 0.75f), PadButtons.A | PadButtons.RB | PadButtons.Down, 900, 880), i);
        _input = _input with { Glyphs = 0, GlyphSetting = 9 };  // AUTO is never a family hints draw; an unknown setting is Auto
        Assert.Equal(UiGlyphFamily.Xbox, UiWidgets.Input.Glyphs);
        Assert.Equal(UiGlyphFamily.Auto, UiWidgets.Input.GlyphSetting);
        Assert.True(UiWidgets.SetGlyphs(UiGlyphFamily.Switch));
        Assert.Equal("glyphs 3", Last);

        FakeUiTable.Other.Remove(WidgetsNative.Service);
        WidgetsNative.ResetForTests();
        Assert.False(UiWidgets.Available);
        var d = UiWidgets.Input;
        Assert.Equal(UiInputDevice.KeyboardMouse, d.Device);
        Assert.Equal(UiGlyphFamily.Xbox, d.Glyphs);
        Assert.False(d.Live);
        Assert.False(UiWidgets.SetGlyphs(UiGlyphFamily.Xbox));
    }

    [Fact]
    public void Without_kiln_ui_widgets_every_widget_draws_nothing_and_answers_no()
    {
        FakeUiTable.Other.Remove(WidgetsNative.Service);
        WidgetsNative.ResetForTests();
        Assert.False(UiWidgets.Available);
        var b = true;
        var f = 1f;
        var i = 0;
        var s = "x";
        Assert.False(_ui.ActionButton("A"));
        Assert.False(_ui.Toggle("T", ref b));
        Assert.False(_ui.CheckOption("C", ref b));
        Assert.False(_ui.ValueSlider("S", ref f, 0, 2));
        Assert.False(_ui.Dropdown("D", ref i, ["a"]));
        Assert.False(_ui.TextBox("T", ref s));
        Assert.False(_ui.SearchField("##s", ref s));
        Assert.False(_ui.TabStrip("t", ["a"], ref i));
        _ui.SectionDivider("X");
        Assert.Equal(UiWidgetResult.None, _ui.ValueRow("k", "v"));
        Assert.Equal(UiWidgetResult.None, _ui.StateBadge("On", UiTone.Ok));
        Assert.False(_ui.KeyHint(UiHintAction.Confirm, "OK"));
        Assert.Equal(-1, _ui.HintBar([new(UiHintAction.Confirm, "OK")]));
        Assert.Equal(UiWidgetResult.None, _ui.InfoTip("t"));
        Assert.Equal(UiWidgetResult.None, _ui.InfoLine("t"));
        _ui.FocusRing(0, 0, 1, 1);
        Assert.False(_ui.BeginGamePanel("p", UiPanelStyle.Plain));
        _ui.EndGamePanel();
        Assert.False(_ui.ListRow("r", default));
        Assert.False(_ui.Card("c", default));
        Assert.False(_ui.ItemSlotTile("i", null));
        Assert.Equal(UiWidgetResult.None, _ui.Meter("m", 0.5f));
        _ui.PlaceNextWidget(0, 0, 1, 1);
        Assert.Equal(default, _ui.LastWidget);
        var list = new UiScrollList();
        Assert.False(list.Begin(_ui, "l", 10, 82));
        list.End();
        Assert.True(b);
        Assert.Equal(1f, f);
        Assert.Equal("x", s);
        Assert.Empty(Calls);
        Assert.Empty(Widths);
    }
}
