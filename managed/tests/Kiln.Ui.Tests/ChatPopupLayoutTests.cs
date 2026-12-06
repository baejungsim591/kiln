// SPDX-License-Identifier: MIT
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Kiln.FakeUi;
using Xunit;

namespace Kiln.UiTests;

// Drive the actual panels, not just their sizing formulas. The layout recorder follows vendored ImGui 1.93:
// Begin latches WindowPadding; BeginChild without FrameStyle adds no FramePadding/border to ContentSize;
// ItemSize truncates each cursor advance and excludes the LAST ItemSpacing from CursorMaxPos. Selectable's
// half-spacing hit-box expansion is not part of ItemSize. EndChild submits the child's outer size to its parent.
[Collection(UiSerial.Name)]
public sealed unsafe class ChatPopupLayoutTests : IDisposable
{
    private readonly IKilnBackend _previous = Backend.Current;
    private readonly ChatCompletionPanel.ReplaceEditor _replace = ChatCompletionPanel.Replace;
    private readonly UiDraw _ui = new();
    private static ChatPopupLayoutTests _test = null!;
    private readonly Stack<(UiStyleVar Var, float X, float Y)> _vars = [];
    private readonly Stack<float> _fonts = [];
    private readonly Stack<Window> _windows = [];
    private readonly List<Window> _ended = [];
    private readonly List<int> _scrollRows = [];
    private readonly List<string> _errors = [];
    private readonly List<uint> _chatOps = [];  // the completion slot's operations, in order
    private readonly List<uint> _listOpen = [];  // op 2's list_open, in order (2: a chat line's choices list has the keys)
    private float _padX = 40, _padY = 40, _gap = 30, _font = 17, _textScale = 1;
    private float _nextHeight;
    private bool _windowVisible = true, _childVisible = true, _click;
    private int _lookDepth, _row;
    private UiNative.ChatSearch _search;
    private UiNative.ChatCompletion _completion;

    private sealed class Window(float height, float padY)
    {
        public readonly float Height = height, PadY = padY;
        public float Cursor = padY, Content, ChildBottom;
    }

    public ChatPopupLayoutTests()
    {
        _test = this;
        FakeUiTable.Install();
        // Keep the standard fake's safe no-op base slots, and add the private chat snapshot tails.
        var table = (UiNative.TableSearch*)NativeMemory.AllocZeroed((nuint)sizeof(UiNative.TableSearch));
        Buffer.MemoryCopy(FakeUiTable.Table, table, sizeof(UiNative.TableSearch), sizeof(UiNative.Table4));
        NativeMemory.Free(FakeUiTable.Table);
        FakeUiTable.Table = (UiNative.Table4*)table;
        ref var t = ref FakeUiTable.Table->Base.Base.Base;
        t.Header.Size = (uint)sizeof(UiNative.TableSearch);
        t.Begin = &Begin;
        t.End = &End;
        t.EndChild = &EndChild;
        t.Text = &Text;
        t.TextSize = &TextSize;
        t.SetNextWindowSize = &NextSize;
        t.PushStyle = &PushLook;
        t.PopStyle = &PopLook;
        ref var t3 = ref FakeUiTable.Table->Base;
        t3.PushVar = &PushVar;
        t3.PopVar = &PopVar;
        t3.PushFontSize = &PushFont;
        t3.PopFontSize = &PopFont;
        t3.BeginChildEx = &BeginChild;
        t3.SelectableEx = &Selectable;
        t3.SetScrollHereY = &ScrollHere;
        ((UiNative.TableChat*)table)->ChatCompletion = &Chat;
        table->ChatSearchFn = &Search;
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        _ui.Frame = new UiNative.Frame { Width = 1920, Height = 1080, DpiScale = 1, Number = 3212 };
        _completion = new UiNative.ChatCompletion { Focused = 1, Field = 9, Cursor = 3, TextLen = 3,
            X = 40, Y = 900, Width = 600, Height = 40 };
        _completion.Text[0] = (byte)'/'; _completion.Text[1] = (byte)'h'; _completion.Text[2] = (byte)'e';
        _search = new UiNative.ChatSearch { Active = 1, Count = 1, Total = 1,
            X = 40, Y = 900, Width = 600, Height = 40 };
        Seed(1);
        ChatCompletionPanel.Replace = (in UiNative.ChatCompletion input, string expected, string replacement) => true;
    }

    public void Dispose()
    {
        ChatCompletionPanel.Replace = _replace;
        _search.Active = 0;
        ChatSearchPanel.Draw(_ui);
        typeof(ChatCompletionPanel).GetMethod("Reset", BindingFlags.NonPublic | BindingFlags.Static)!.Invoke(null, null);
        UiNative.ResetForTests();
        Backend.Current = _previous;
        FakeUiTable.Free();
    }

    private static void Set(string name, object? value) => typeof(ChatCompletionPanel)
        .GetField(name, BindingFlags.NonPublic | BindingFlags.Static)!.SetValue(null, value);

    private static void Seed(int count)
    {
        Set("_line", "/he"); Set("_field", 9u); Set("_prefix", "/"); Set("_requestId", 0u);
        Set("_suggestions", Enumerable.Range(0, count).Select(i => "help" + i).ToArray());
        Set("_selected", 0); Set("_active", false); Set("_dismissed", false); Set("_expectedEdit", null);
    }

    private void Draw(bool search)
    {
        _search.Active = search ? 1u : 0u;
        if (search) ChatSearchPanel.Draw(_ui);
        else ChatCompletionPanel.Draw(_ui);
    }

    [Theory]
    [InlineData(false, 1f, 1f, 1)]
    [InlineData(true, 1.32f, 1.25f, 1)]
    [InlineData(false, 1.32f, 1f, 10)]
    [InlineData(true, 0.75f, 0.9f, 10)]
    [InlineData(false, 1f, 2.5f, 2)]
    public void ActualPanelsFitLatchedPaddingAndImGuiItemExtents(bool search, float scale, float textScale, int count)
    {
        _ui.Frame.DpiScale = scale;
        _textScale = textScale;
        _search.Count = _search.Total = (uint)count;
        Seed(count);
        Draw(search);
        var child = _ended[0];
        var popup = _ended[1];
        Assert.Equal(4f * scale, child.PadY); // not the popup's 10, nor the look's original 40
        Assert.True(child.Content + 2 * child.PadY <= child.Height,
            $"ImGui would scroll: content {child.Content}, padding {child.PadY}, height {child.Height}");
        Assert.True(popup.ChildBottom <= popup.Height - popup.PadY);
        AssertBalanced();
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void LargeScaledListsShrinkTheChildToTheAvailableScreenSpace(bool search)
    {
        _ui.Frame.Height = 720;
        _ui.Frame.DpiScale = 2.25f;
        _completion.Y = _search.Y = 650;
        _search.Count = _search.Total = 10;
        Seed(10);
        Draw(search);
        var child = _ended[0];
        var popup = _ended[1];
        Assert.True(popup.Height <= 650 - 5 - 4, $"error Popup height {popup.Height} exceeds the space above chat (641)");
        Assert.True(popup.ChildBottom <= popup.Height - popup.PadY);
        Assert.True(child.Content + 2 * child.PadY > child.Height); // rows, not the popup/header, must scroll
        AssertBalanced();
    }

    [Fact]
    public void An_open_chat_line_choices_list_keeps_the_fields_keys_from_completion()
    {
        // 0.2.0-dev.32.13: while a clicked chat line's choices list is open it reads the field's key actions (op 1) and
        // holds kiln.ui's key state itself; completion neither reads (it would take the list's Enter) nor resets it.
        _search.Active = 0;
        var line = new ChatLineAction(0, ChatLineActions.Copy, "a", "a", "Click to copy");
        ChatActionPopup.Open(0x80000001, [line, line with { Index = 1, Label = "b" }], 100, 800);
        try
        {
            _chatOps.Clear();
            ChatCompletionPanel.Draw(_ui);
            Assert.Empty(_chatOps);
            Assert.Empty(_ended);  // no completion list drawn
        }
        finally { ChatActionPopup.ResetForTests(); }
        Seed(1);
        ChatCompletionPanel.Draw(_ui);
        Assert.Contains(1u, _chatOps);  // closed: completion is back
    }

    [Fact]
    public void Typing_in_the_field_closes_an_open_choices_list_and_gives_Enter_back_to_the_line()
    {
        // review-chat-choices: a list the player clicked open held the field's Enter for as long as it stayed open (15
        // seconds unused), so a player who clicked a line, then typed a message and pressed Enter ran the selected choice (a
        // /tp, a server callback) instead of sending the message. Typing means the player moved on: the list closes, a key
        // that came with the edit is dropped, and the keys are the game's again.
        var copied = new List<string>();
        ChatLineActions.CopyText = t =>
        {
            copied.Add(t);
            return true;
        };
        ChatActionPopup.ChatOpen = () => true;
        try
        {
            ChatLineActions.Remember(null, 1, ChatLinesCodec.Write(new ChatRichLine(0x80000021, ChatLineCategory.Mod, "m",
                ChatText.Of("a").OnClick(ClickAction.Copy("a")).Append(ChatText.Of("b").OnClick(ClickAction.Copy("b"))))));
            _search.Active = 0;
            Assert.True(ChatLineActions.Click(0x80000021, 100, 800));
            ChatActionPopup.Draw(_ui);
            Assert.Equal(2u, _listOpen.Last());  // the list has the field's keys
            ChatActionPopup.Draw(_ui);
            Assert.True(ChatActionPopup.IsOpen);  // the field unchanged: it stays

            // the player types ("/he" -> "/hel"); the Enter that sends it comes with the edit
            _completion.Text[3] = (byte)'l';
            _completion.TextLen = _completion.Cursor = 4;
            _completion.Action = UiNative.ChatActionChoose;
            ChatActionPopup.Draw(_ui);
            Assert.False(ChatActionPopup.IsOpen);
            Assert.Empty(copied);                // no choice ran
            Assert.Equal(0u, _listOpen.Last());  // kiln.ui hands Enter back: the next one sends the line
        }
        finally
        {
            ChatLineActions.ResetForTests();
            ChatActionPopup.ChatOpen = ChatActionPopup.NativeChatOpen;
        }
    }

    [Fact]
    public void KeyboardSelectionScrollsPastTenAndWrapsWithoutPinningManualScrolling()
    {
        Seed(20);
        Draw(false);
        _scrollRows.Clear();
        Set("_active", true); Set("_selected", 10);
        Draw(false);
        Assert.True(_scrollRows.SequenceEqual(new[] { 10 }),
            "error Keyboard selection past row ten did not request scrolling to row 10");
        _scrollRows.Clear();
        Draw(false);
        Assert.Empty(_scrollRows); // same selected row: leave a player's wheel scrolling alone
        Set("_selected", 0);
        Draw(false);
        Assert.Equal(new[] { 0 }, _scrollRows);
        _scrollRows.Clear();
        Seed(1); // new reply after a long scrolled list, even with the same selected index
        Draw(false);
        Assert.Equal(new[] { 0 }, _scrollRows);
        AssertBalanced();
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void ShrinkingTheViewportKeepsTheSelectedRowVisibleInBothPanels(bool search)
    {
        Seed(10);
        Set("_selected", 9);
        _search.Count = _search.Total = 10;
        _search.Selected = 9;
        Draw(search);
        _scrollRows.Clear();
        _ui.Frame.Height = 480;
        _completion.Y = _search.Y = 420;
        Draw(search);
        Assert.True(_scrollRows.SequenceEqual(new[] { 9 }),
            "error A resized popup did not keep selected row 9 visible");
        AssertBalanced();
    }

    [Fact]
    public void FailedAcceptanceClosesChildAndWindowBeforePoppingTheLook()
    {
        _click = true;
        ChatCompletionPanel.Replace = (in UiNative.ChatCompletion input, string expected, string replacement) =>
            throw new InvalidOperationException("test editor failure");
        var error = Assert.Throws<InvalidOperationException>(() => Draw(false));
        Assert.Equal("test editor failure", error.Message);
        AssertBalanced();
        Assert.Equal(2, _ended.Count);
    }

    [Theory]
    [InlineData(false, false)]
    [InlineData(false, true)]
    [InlineData(true, false)]
    [InlineData(true, true)]
    public void ClippedBeginCallsStillEndAndBalance(bool search, bool child)
    {
        if (child) _childVisible = false;
        else _windowVisible = false;
        Draw(search);
        AssertBalanced();
        Assert.Equal(child ? 2 : 1, _ended.Count);
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void ChatLogClippedBeginCallsStillEndAndBalance(bool child)
    {
        ChatLogPanel.ResetForTests();
        try
        {
            ChatLogPanel.ReadAll = () => new ChatLogPage(1, 1, 1, 2000, []);
            ChatLogPanel.LogAvailable = () => true;
            ChatLogPanel.SendKey = (_, _) => true;
            ChatLogPanel.BoundKey = () => null;
            ChatLogPanel.ReadKeys = () =>
            {
                var field = _completion;
                field.ListOpen = 1;
                return field;
            };
            ChatLogPanel.Open();
            if (child) _childVisible = false;
            else _windowVisible = false;
            ChatLogPanel.Draw(_ui);
            AssertBalanced();
            Assert.Equal(child ? 2 : 1, _ended.Count);
        }
        finally { ChatLogPanel.ResetForTests(); }
    }

    private void AssertBalanced()
    {
        Assert.True(_errors.Count == 0, "error " + string.Join("; ", _errors));
        Assert.True(_windows.Count == 0, $"error {_windows.Count} unclosed ImGui windows");
        Assert.Empty(_vars);
        Assert.Empty(_fonts);
        Assert.Equal(0, _lookDepth);
        Assert.Equal(0, _ui.LookDepth);
    }

    private static void Item(float height)
    {
        var w = _test._windows.Peek();
        w.Cursor = MathF.Truncate(w.Cursor + height + _test._gap);
        w.Content = MathF.Max(w.Content, w.Cursor - _test._gap - w.PadY);
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PushLook(uint style) => _test._lookDepth++;
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PopLook()
    {
        if (_test._windows.Count != 0) _test._errors.Add("Look popped before EndChild/EndWindow");
        _test._lookDepth--;
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PushVar(uint slot, float x, float y)
    {
        var t = _test;
        var v = (UiStyleVar)slot;
        t._vars.Push((v, v == UiStyleVar.WindowPadding ? t._padX : 0,
            v == UiStyleVar.WindowPadding ? t._padY : t._gap));
        if (v == UiStyleVar.WindowPadding) { t._padX = x; t._padY = y; }
        else if (v == UiStyleVar.ItemSpacing) t._gap = y;
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PopVar(uint count)
    {
        for (var i = 0u; i < count; i++)
        {
            var v = _test._vars.Pop();
            if (v.Var == UiStyleVar.WindowPadding) { _test._padX = v.X; _test._padY = v.Y; }
            else if (v.Var == UiStyleVar.ItemSpacing) _test._gap = v.Y;
        }
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PushFont(float size) { _test._fonts.Push(_test._font); _test._font = size; }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void PopFont() => _test._font = _test._fonts.Pop();
    private static float TextHeight(string text) => (1 + text.Count(c => c == '\n')) * _test._font *
        _test._ui.Scale * _test._textScale;
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void TextSize(NativeStr text, float size, float* width, float* height)
    {
        *width = 100;
        *height = TextHeight(text.ToString());
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void Text(NativeStr text) => Item(TextHeight(text.ToString()));
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void NextSize(float width, float height, uint condition) => _test._nextHeight = height;
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte Begin(NativeStr title, byte* open, uint flags)
    {
        _test._windows.Push(new Window(_test._nextHeight, _test._padY));
        return _test._windowVisible ? (byte)1 : (byte)0;
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte BeginChild(NativeStr id, float width, float height, uint flags, uint windowFlags)
    {
        if ((flags & (uint)UiChildFlags.FrameStyle) != 0) _test._errors.Add("Unexpected FramePadding layout");
        _test._windows.Push(new Window(height, _test._padY));
        _test._row = -1;
        return _test._childVisible ? (byte)1 : (byte)0;
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void EndChild()
    {
        var child = _test._windows.Pop();
        _test._ended.Add(child);
        var parent = _test._windows.Peek();
        parent.ChildBottom = parent.Cursor + child.Height;
        Item(child.Height);
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void End() => _test._ended.Add(_test._windows.Pop());
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static byte Selectable(NativeStr label, byte selected, uint flags, float width, float height)
    {
        _test._row++;
        if (height < TextHeight("Ag")) _test._errors.Add("Row glyphs clipped: wrong measurement font scope");
        Item(height);
        var click = _test._click;
        _test._click = false;
        return click ? (byte)1 : (byte)0;
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static void ScrollHere(float ratio) => _test._scrollRows.Add(_test._row);
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Chat(UiNative.ChatCompletion* io)
    {
        _test._chatOps.Add(io->Operation);
        if (io->Operation == 2) _test._listOpen.Add(io->ListOpen);
        if (io->Operation == 1) *io = _test._completion;
        return 0;
    }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Search(UiNative.ChatSearch* io)
    {
        if (io->Operation == 1) *io = _test._search;
        return 0;
    }
}
