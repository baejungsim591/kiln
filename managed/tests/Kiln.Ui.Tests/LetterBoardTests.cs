// SPDX-License-Identifier: MIT
// The pad letter board (UiLetterBoard, 0.2.0-dev.32.2): its keys and text rules, and one frame of its drawing against a
// fake kiln.ui table (keys clicked, the controller's shortcuts, Enter in the text, typing on a keyboard).
using Kiln.FakeUi;
using Xunit;

#pragma warning disable KILNX033 // the experimental board under test

namespace Kiln.LetterBoardTests;

[Collection(UiSerial.Name)]
public sealed class LetterBoardTests : IDisposable
{
    private readonly IKilnBackend _previous;
    private readonly UiDraw _ui = new();

    public LetterBoardTests()
    {
        _previous = Backend.Current;
        FakeUiTable.Install();
        Backend.Current = new FakeUiTable.Backend();
        UiNative.ResetForTests();
        UiLetterBoard.ResetForTests();
    }

    public void Dispose()
    {
        Backend.Current = _previous;
        UiNative.ResetForTests();
        UiLetterBoard.ResetForTests();
        FakeUiTable.Free();
    }

    // ---- the keys and the text ----

    [Fact]
    public void The_board_is_the_designs_forty_keys_in_rows_of_eight()
    {
        Assert.Equal("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,!?", UiLetterBoard.Letters);
        Assert.Equal(8, UiLetterBoard.Columns);
        Assert.Equal(0, UiLetterBoard.Letters.Length % UiLetterBoard.Columns);
    }

    [Fact]
    public void Letters_type_in_the_boards_case_and_other_keys_as_they_are()
    {
        var b = new UiLetterBoard();
        Assert.True(b.Capitals);
        Assert.True(b.Press('w'));
        b.Capitals = false;
        Assert.True(b.Press('E'));
        Assert.True(b.Press('l'));
        Assert.True(b.Press(' '));
        Assert.True(b.Press('7'));
        Assert.True(b.Press('!'));
        Assert.Equal("Wel 7!", b.Text);
    }

    [Fact]
    public void Only_the_boards_keys_and_space_are_keys()
    {
        var b = new UiLetterBoard();
        foreach (var c in "#é\t\n-_é中")
            Assert.False(b.Press(c));
        Assert.Equal("", b.Text);
    }

    [Fact]
    public void Letters_that_upper_case_to_a_key_are_not_keys()
    {
        // the dotless i and the long s upper-case (invariant) to I and S; each is two UTF-8 bytes, so typing one into a
        // one-byte board would have gone past MaxBytes
        var b = new UiLetterBoard(1);
        Assert.False(b.Press('ı'));
        Assert.False(b.Press('ſ'));
        Assert.Equal("", b.Text);
        Assert.True(b.Press('i'));
        Assert.Equal("I", b.Text);
    }

    [Fact]
    public void A_long_text_is_cut_in_one_pass()
    {
        // 420 000 bytes for a 65 536-byte board (the old cut measured every prefix again: seconds on the render thread).
        // 7 bytes a group (é 2, the emoji 4, a 1): 9362 groups are 65 534 bytes, then é fits and the emoji does not
        var b = new UiLetterBoard(1 << 16);
        b.Text = string.Concat(Enumerable.Repeat("\u00E9\U0001F525a", 60_000));
        Assert.Equal(1 << 16, System.Text.Encoding.UTF8.GetByteCount(b.Text));
        Assert.EndsWith("a\u00E9", b.Text);
        Assert.Equal("\u00E9\U0001F525", UiLetterBoard.Fit("\u00E9\U0001F525a", 6));  // 2 + 4 bytes, the a does not fit
    }

    [Fact]
    public void A_key_that_does_not_fit_does_nothing()
    {
        var b = new UiLetterBoard(3);
        Assert.True(b.Press('A'));
        Assert.True(b.Press('B'));
        Assert.True(b.Press('C'));
        Assert.False(b.Press('D'));
        Assert.False(b.Press(' '));
        Assert.Equal("ABC", b.Text);
    }

    [Fact]
    public void Backspace_takes_a_whole_character()
    {
        var b = new UiLetterBoard();
        b.Text = "ab\U0001F525é";  // an emoji (a surrogate pair), then e and a combining acute accent
        Assert.True(b.Backspace());
        Assert.Equal("ab\U0001F525", b.Text);
        Assert.True(b.Backspace());
        Assert.Equal("ab", b.Text);
        Assert.True(b.Backspace());
        Assert.True(b.Backspace());
        Assert.False(b.Backspace());
        Assert.Equal("", b.Text);
    }

    [Fact]
    public void Clear_empties_it()
    {
        var b = new UiLetterBoard();
        Assert.False(b.Clear());
        b.Open("Embervale");
        Assert.True(b.Clear());
        Assert.Equal("", b.Text);
    }

    [Fact]
    public void A_longer_text_is_cut_at_a_characters_end()
    {
        var b = new UiLetterBoard(5);
        b.Text = "éééé";  // two bytes each
        Assert.Equal("éé", b.Text);
        b.Text = "a\U0001F525b";  // the emoji takes four bytes: 1 + 4 = 5
        Assert.Equal("a\U0001F525", b.Text);
        b.Text = "ab\U0001F525";  // 2 + 4: the emoji does not fit and is not split
        Assert.Equal("ab", b.Text);
        b.Text = null!;
        Assert.Equal("", b.Text);
        Assert.Equal("abc", UiLetterBoard.Fit("abc", 3));
    }

    [Fact]
    public void The_size_is_checked()
    {
        Assert.Throws<ArgumentOutOfRangeException>(() => new UiLetterBoard(0));
        Assert.Throws<ArgumentOutOfRangeException>(() => new UiLetterBoard((1 << 16) + 1));
        Assert.Equal(80, new UiLetterBoard(80).MaxBytes);
    }

    // ---- one frame ----

    [Fact]
    public void A_clicked_key_types_and_says_changed()
    {
        var b = new UiLetterBoard();
        FakeUiTable.Click = "K" + UiLetterBoard.KeyId;
        Assert.Equal(UiLetterBoardResult.Changed, b.Draw(_ui, "Show results"));
        Assert.Equal("K", b.Text);
        Assert.Equal(UiLetterBoardResult.None, b.Draw(_ui, "Show results"));
    }

    [Fact]
    public void Without_capitals_the_keys_show_and_type_small_letters()
    {
        var b = new UiLetterBoard { Capitals = false };
        FakeUiTable.Click = "q" + UiLetterBoard.KeyId;  // the key's label is the small letter
        Assert.Equal(UiLetterBoardResult.Changed, b.Draw(_ui, "Use greeting"));
        Assert.Equal("q", b.Text);
    }

    [Fact]
    public void The_action_row_shifts_spaces_deletes_clears_and_submits()
    {
        var b = new UiLetterBoard();
        b.Open("Hi");
        FakeUiTable.Click = KilnText.T("letterboard.capitals") + "##";  // the label in the player's language
        Assert.Equal(UiLetterBoardResult.None, b.Draw(_ui, "Go"));
        Assert.False(b.Capitals);
        FakeUiTable.Click = KilnText.T("letterboard.space") + "##";
        Assert.Equal(UiLetterBoardResult.Changed, b.Draw(_ui, "Go"));
        Assert.Equal("Hi ", b.Text);
        FakeUiTable.Click = KilnText.T("letterboard.delete") + "##";
        Assert.Equal(UiLetterBoardResult.Changed, b.Draw(_ui, "Go"));
        Assert.Equal("Hi", b.Text);
        FakeUiTable.Click = KilnText.T("letterboard.clear") + "##";
        Assert.Equal(UiLetterBoardResult.Changed, b.Draw(_ui, "Go"));
        Assert.Equal("", b.Text);
        FakeUiTable.Click = "Go##kiln.letterboard.submit";
        Assert.Equal(UiLetterBoardResult.Submitted, b.Draw(_ui, "Go"));
    }

    [Fact]
    public void The_controllers_shortcuts()
    {
        var b = new UiLetterBoard();
        b.Open("AB");
        FakeUiTable.Pressed.Add(UiKey.GamepadX);  // X / Square: delete
        Assert.Equal(UiLetterBoardResult.Changed, b.Draw(_ui, "Go"));
        Assert.Equal("A", b.Text);
        FakeUiTable.Pressed.Clear();
        FakeUiTable.Pressed.Add(UiKey.GamepadY);  // Y / Triangle: a space
        Assert.Equal(UiLetterBoardResult.Changed, b.Draw(_ui, "Go"));
        Assert.Equal("A ", b.Text);
        FakeUiTable.Pressed.Clear();
        FakeUiTable.Pressed.Add(UiKey.GamepadLT);  // LT: capitals
        Assert.Equal(UiLetterBoardResult.None, b.Draw(_ui, "Go"));
        Assert.False(b.Capitals);
        FakeUiTable.Pressed.Clear();
        FakeUiTable.Pressed.Add(UiKey.GamepadStart);  // Start / Options: submit
        Assert.Equal(UiLetterBoardResult.Submitted, b.Draw(_ui, "Go"));
        FakeUiTable.Pressed.Clear();
        FakeUiTable.Pressed.Add(UiKey.GamepadB);  // B / Circle: cancel
        Assert.Equal(UiLetterBoardResult.Cancelled, b.Draw(_ui, "Go"));
        FakeUiTable.Pressed.Clear();
        FakeUiTable.Pressed.Add(UiKey.Escape);
        Assert.Equal(UiLetterBoardResult.Cancelled, b.Draw(_ui, "Go"));
        Assert.Equal("A ", b.Text);  // a cancel leaves the text as it was: the caller drops it
    }

    // ---- Back: the board's before the window's (0.2.0-dev.32.23) ----

    [Fact]
    public void An_open_board_has_B_and_Escape_before_the_window_around_it()
    {
        var b = new UiLetterBoard();
        Assert.False(b.IsOpen);
        b.Open("AB");
        Assert.True(b.IsOpen);
        _ui.Frame.Number = 10;
        Assert.Equal(UiLetterBoardResult.None, b.Draw(_ui, "Go"));
        // the next frame: B is pressed; the window reads it before the board draws, and after
        _ui.Frame.Number = 11;
        FakeUiTable.Pressed.Add(UiKey.GamepadB);
        FakeUiTable.Pressed.Add(UiKey.Escape);
        Assert.False(_ui.KeyPressed(UiKey.GamepadB));
        Assert.False(_ui.KeyPressed(UiKey.Escape, claim: true));
        FakeUiTable.Pressed.Add(UiKey.GamepadY);
        Assert.True(_ui.KeyPressed(UiKey.GamepadY));  // other keys are the window's as ever
        FakeUiTable.Pressed.Remove(UiKey.GamepadY);
        Assert.Equal(UiLetterBoardResult.Cancelled, b.Draw(_ui, "Go"));
        Assert.False(b.IsOpen);
        Assert.False(_ui.KeyPressed(UiKey.GamepadB));  // the cancelling press is the board's alone, all frame
        // the press after it is the window's again
        _ui.Frame.Number = 12;
        Assert.True(_ui.KeyPressed(UiKey.GamepadB));
        Assert.True(_ui.KeyPressed(UiKey.Escape));
    }

    [Fact]
    public void A_board_not_drawn_any_more_lets_Back_go()
    {
        var b = new UiLetterBoard();
        _ui.Frame.Number = 20;
        b.Draw(_ui, "Go");  // drawn without Open: showing all the same
        Assert.True(b.IsOpen);
        FakeUiTable.Pressed.Add(UiKey.GamepadB);
        _ui.Frame.Number = 22;  // a frame went by without it: the window closed it some other way
        Assert.True(_ui.KeyPressed(UiKey.GamepadB));
        // closed by the caller: Back is the window's at once
        _ui.Frame.Number = 23;
        b.Draw(_ui, "Go");
        b.Close();
        Assert.False(b.IsOpen);
        Assert.False(UiLetterBoard.KeyBack());
        _ui.Frame.Number = 24;
        Assert.True(_ui.KeyPressed(UiKey.GamepadB));
    }

    [Fact]
    public void Escape_on_the_window_thread_is_the_boards_and_not_its_screens()
    {
        Assert.False(UiLetterBoard.KeyBack());  // no board: the screen closes as before
        var b = new UiLetterBoard();
        b.Open();
        Assert.False(UiLetterBoard.KeyBack());  // opened but never drawn
        _ui.Frame.Number = 30;
        b.Draw(_ui, "Go");
        Assert.True(UiLetterBoard.KeyBack());
        // the board's next frame cancels on it, even when Dear ImGui did not see the press
        _ui.Frame.Number = 31;
        Assert.Equal(UiLetterBoardResult.Cancelled, b.Draw(_ui, "Go"));
        Assert.False(UiLetterBoard.KeyBack());
        // an Escape for its last showing never cancels the next one
        b.Open();
        _ui.Frame.Number = 32;
        b.Draw(_ui, "Go");
        Assert.True(UiLetterBoard.KeyBack());
        b.Open("again");
        Assert.Equal(UiLetterBoardResult.None, b.Draw(_ui, "Go"));
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void TheFirstEscapeClosesTheBoardAndTheNextClosesItsScreen(bool textInput)
    {
        using var screen = UiEngine.AddScreen(new UiScreen("Letter board", _ => { }, new UiScreenOptions(), null));
        screen.Open();
        var board = new UiLetterBoard();
        board.Open();
        _ui.Frame.Number = 50;
        board.Draw(_ui, "Go");
        var key = new UiNative.Key { Size = 24, Vk = 0x1B, Down = 1, Captured = 1, TextInput = textInput ? (byte)1 : (byte)0 };
        UiEngine.Key(key);
        Assert.True(screen.IsOpen);
        // The native input path also feeds Escape into ImGui, even when the managed subscriber consumes it.
        FakeUiTable.Pressed.Add(UiKey.Escape);
        _ui.Frame.Number = 51;
        Assert.Equal(UiLetterBoardResult.Cancelled, board.Draw(_ui, "Go"));
        Assert.True(screen.IsOpen);
        FakeUiTable.Pressed.Clear();
        UiEngine.Key(key with { Down = 0 });
        UiEngine.Key(key with { TextInput = 0 });
        Assert.False(screen.IsOpen);
    }

    [Fact]
    public void Kiln_menus_Back_waits_for_the_board()
    {
        var b = new UiLetterBoard();
        _ui.Frame.Number = 40;
        b.Draw(_ui, "Go");
        Assert.True(UiWidgets.HeldBack(41));  // drawn last frame: this frame's Esc / B is the board's
        _ui.Frame.Number = 41;
        FakeUiTable.Pressed.Add(UiKey.GamepadB);
        Assert.Equal(UiLetterBoardResult.Cancelled, b.Draw(_ui, "Go"));
        Assert.True(UiWidgets.HeldBack(41));
    }

    [Fact]
    public void A_cancel_wins_over_a_submit_in_the_same_frame()
    {
        var b = new UiLetterBoard();
        FakeUiTable.Pressed.Add(UiKey.GamepadStart);
        FakeUiTable.Pressed.Add(UiKey.GamepadB);
        Assert.Equal(UiLetterBoardResult.Cancelled, b.Draw(_ui, "Go"));
    }

    [Fact]
    public void Typing_on_a_keyboard_changes_the_text_and_Enter_there_submits()
    {
        var b = new UiLetterBoard(10);
        FakeUiTable.FieldLabel = UiLetterBoard.FieldLabel;
        FakeUiTable.Type = _ => "Lantern Keeper";  // longer than the board takes: ImGui's buffer keeps 10 bytes
        Assert.Equal(UiLetterBoardResult.Changed, b.Draw(_ui, "Go"));
        Assert.Equal("Lantern Ke", b.Text);
        Assert.Equal(11, FakeUiTable.Fields[^1].Capacity);  // MaxBytes and the NUL
        FakeUiTable.Type = null;
        FakeUiTable.Pressed.Add(UiKey.Enter);
        Assert.Equal(UiLetterBoardResult.None, b.Draw(_ui, "Go"));  // the text does not have the keyboard: a key's Enter
        FakeUiTable.Item = new UiNative.Item { Focused = 1 };
        Assert.Equal(UiLetterBoardResult.Submitted, b.Draw(_ui, "Go"));
    }
}
