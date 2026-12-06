// SPDX-License-Identifier: MIT
namespace Kiln;

internal enum CommandIndexStatus { NoWorld, Unsupported, Waiting, Ready, NoAnswer }
internal enum CommandIndexLink { NoWorld, Connecting, Unsupported, Available }

/// <summary>Render-thread lifecycle. A timeout retries once; a fresh answer never causes periodic requests. With
/// <c>prefetch</c> (since 0.2.0-dev.32.24) a new link is asked once, browser closed or not: the chat's usage hint and the
/// server's sensitive commands come from the same list.</summary>
internal sealed class CommandBrowserModel
{
    internal CommandIndexReply? Reply { get; private set; }
    internal CommandIndexStatus Status { get; private set; }
    internal uint Waiting { get; private set; }
    internal Action? ConnectionChanged;
    private object? _peer;
    private uint _world;
    private CommandIndexLink _link;
    private bool _open, _retried;
    private long _sent = long.MinValue / 2, _received;
    internal bool CanRefresh(long now) => _link == CommandIndexLink.Available && now - _sent >= 2000;
    internal bool Update(object? peer, uint world, CommandIndexLink link, bool open, long now, Func<uint> ask, bool prefetch = false)
    {
        var changed = !ReferenceEquals(peer, _peer) || world != _world || link != _link;
        if (changed)
        {
            ConnectionChanged?.Invoke();
            _peer = peer; _world = world; _link = link;
            Reply = null; Waiting = 0; _sent = long.MinValue / 2;
            Status = link switch { CommandIndexLink.NoWorld => CommandIndexStatus.NoWorld,
                CommandIndexLink.Unsupported => CommandIndexStatus.Unsupported, _ => CommandIndexStatus.Waiting };
        }
        if (link == CommandIndexLink.Available && (open || prefetch && (changed || Waiting != 0)))
        {
            if (changed || (open && !_open && (Reply is null || now - _received >= 30000))) Refresh(now, ask);
            else if (Waiting != 0 && now - _sent >= 5000)
            {
                if (!_retried) { Send(now, ask); _retried = true; }
                else { Waiting = 0; Status = CommandIndexStatus.NoAnswer; }
            }
        }
        _open = open;
        return changed;
    }
    internal void Refresh(long now, Func<uint> ask)
    {
        if (!CanRefresh(now)) return;
        _retried = false;
        Send(now, ask);
    }
    private void Send(long now, Func<uint> ask)
    {
        _sent = now; Waiting = ask();
        Status = Waiting == 0 ? CommandIndexStatus.NoAnswer : CommandIndexStatus.Waiting;
    }
    internal bool Receive(CommandIndexReply reply, long now)
    {
        if (Waiting == 0 || reply.Id != Waiting) return false;
        Reply = reply; Waiting = 0; _received = now; Status = CommandIndexStatus.Ready;
        return true;
    }
    internal static IEnumerable<CommandIndexEntry> Rows(CommandIndexReply? reply, string? mod, string search) =>
        (reply?.Commands ?? []).Where(c => (mod is null || c.ModId == mod) && Matches(c, search));
    internal static bool Matches(CommandIndexEntry c, string search)
    {
        var text = string.Join(" ", new[] { c.Name, c.Description, c.ModName }.Concat(c.Aliases));
        return search.Split(' ', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries)
            .All(w => text.Contains(w, StringComparison.OrdinalIgnoreCase));
    }
    internal static (string Id, string Name, int Count)[] Groups(CommandIndexReply? reply) =>
        (reply?.Commands ?? []).GroupBy(c => c.ModId).Select(g => (g.Key, g.First().ModName, g.Count()))
            .OrderBy(g => g.ModName, StringComparer.OrdinalIgnoreCase).ToArray();
    internal static string RowText(CommandIndexEntry c, string prefix) => prefix + c.Name;
    internal static string EmptyKey(CommandIndexStatus status) => status switch {
        CommandIndexStatus.NoWorld => "commands.empty.world", CommandIndexStatus.Unsupported => "commands.empty.unsupported",
        CommandIndexStatus.Waiting => "commands.empty.waiting", CommandIndexStatus.NoAnswer => "commands.empty.answer",
        _ => "commands.empty.matches",
    };
}

internal sealed class PendingCommandUse(Action? changed = null)
{
    private string? _line;
    private long _expires;
    internal bool Active => _line is not null;
    internal static string LiteralPrefix(string prefix, string usage)
    {
        if (prefix != "/") return "";
        var words = usage.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        // Legacy usage can spell optional arguments with [] and typed usage with <>.
        var literals = words.TakeWhile(w => !w.Contains('<') && !w.Contains('[')).ToArray();
        if (literals.Length == 0) return "";
        var line = prefix + string.Join(" ", literals) + " ";
        return ChatCompletionRules.RequestText(line) ? line : "";
    }
    internal bool Prepare(string prefix, string usage, bool enabled, long now)
    {
        Clear();
        var line = LiteralPrefix(prefix, usage);
        if (!enabled || line.Length == 0) return false;
        _line = line; _expires = now + 30000;
        changed?.Invoke();
        return true;
    }
    internal void Clear()
    {
        if (_line is null) return;
        _line = null;
        changed?.Invoke();
    }
    internal void Expire(long now) { if (now >= _expires) Clear(); }
    internal string? Take(long now, bool enabled, bool focused, bool searching, string text)
    {
        Expire(now);
        if (!enabled) Clear();
        if (!focused || searching || _line is null) return null;
        var result = text.Length == 0 ? _line : null;
        Clear(); // a draft or one attempted replacement consumes the pending action
        return result;
    }
}

internal static class CommandBrowser
{
    internal static readonly PendingCommandUse Pending = new(UiEngine.Recount);
    internal static readonly CommandBrowserModel Model = new() { ConnectionChanged = () => {
        CommandIndexNetwork.Clear(); Pending.Clear(); _mod = _selected = null;
    } };
    internal static Func<string, bool> CopyText = ClipboardText.Set;
    private static string _search = "";
    private static string? _mod, _selected;
    private static ulong _typingFrame;
    internal static bool Typing(ulong frame) => _typingFrame != 0 && frame <= _typingFrame + 1;

    // What the player picked, shared by the shell's page (PageCommands) and today's page: the search, the mod (its id, a
    // grouping key that is never shown) and the command (its name). A server or world change forgets the mod and the command.
    internal static string Search { get => _search; set => _search = value ?? ""; }
    internal static string? Mod { get => _mod; set => _mod = value; }
    internal static string? Selected { get => _selected; set => _selected = value; }

    /// <summary>The browser is open this frame, so it may ask the server: the native host must still be open (UiEngine calls
    /// before the shell processes a native close), and the shell must be open on Commands, not just drawing its closing
    /// motion. On an older kiln.ui, the old page's Commands tab decides. Render thread (UiEngine's frame).</summary>
    internal static bool Shown(bool shell, bool menuOpen, bool pageShown) => (menuOpen || pageShown) && (shell
        ? KilnShell.Shows(ShellSection.Commands)
        : ModManagerHost.Page.Section == ModManagerSection.Commands);

    /// <summary>The "kiln.commands" key: the Kiln menu on Commands. The shell's section is on its rail in a world (elsewhere the
    /// menu opens where it was); an older kiln.ui shows the old page's Commands tab. Any thread.</summary>
    internal static void OpenMenu()
    {
        ModManagerHost.Page.CancelRequest();
        ModManagerHost.Page.Section = ModManagerSection.Commands;
        KilnShell.Request(ShellSection.Commands);  // opens the menu (Ui.MenuOpen)
    }

    /// <summary>What the browser can do over the link it has: no world; a hosted world (the local path, answered on the server
    /// tick for the local player, once the game knows that player); a joined Kiln server with kiln:commands; anything else
    /// (an older Kiln without the channel, a vanilla server, a refused handshake, no Kiln link) is a server that does not share
    /// its list, and a handshake still running waits.</summary>
    internal static CommandIndexLink LinkOf(bool inGame, bool hosting, bool hasLocalPlayer, NetPeerState? server, bool serverHasChannel) =>
        !inGame ? CommandIndexLink.NoWorld
        : hosting ? (hasLocalPlayer ? CommandIndexLink.Available : CommandIndexLink.Connecting)
        : server == NetPeerState.Ready ? (serverHasChannel ? CommandIndexLink.Available : CommandIndexLink.Unsupported)
        : server == NetPeerState.Connecting ? CommandIndexLink.Connecting : CommandIndexLink.Unsupported;

    // Tests and the UI preview: a link and a server of their own (null / the network's by default).
    internal static Func<CommandIndexLink>? LinkForTests;
    internal static Func<uint> Ask = CommandIndexNetwork.Ask;
    /// <summary>Ask a new link for its list even with the browser closed (#44 leftovers): kiln.ui has the chat (its
    /// chat_lines slot), so the completion list's usage hint and the sensitive commands want it.</summary>
    internal static Func<bool> Prefetch = static () => ChatHistoryNative.Present;
    internal static Func<CommandIndexReply?> TakeReply = static () => CommandIndexNetwork.TakeReply(out var reply) ? reply : null;

    internal static void Update(bool open)
    {
        var peer = Network.Server;
        var world = Client.ClientWorldSession;
        CommandIndexLink link;
        if (LinkForTests is { } fixedLink) link = fixedLink();
        else
        {
            var inGame = Client.InGame;
            var hosting = inGame && Client.IsHosting;
            link = LinkOf(inGame, hosting, hosting && Client.HasLocalPlayer, peer?.State,
                peer is { State: NetPeerState.Ready } && peer.HasChannel(CommandIndexNetwork.ChannelName));
        }
        var now = Environment.TickCount64;
        Pending.Expire(now);
        Model.Update(peer, world, link, open, now, Ask, link == CommandIndexLink.Available && Prefetch());
        if (TakeReply() is { } reply) Model.Receive(reply, now);
        ChatSensitiveSync.Update(Model.Reply);  // kiln.ui keeps no line of the server's sensitive commands
    }
    internal static bool Copy(string prefix, string usage) => CopyText(prefix + usage);

    internal static void Draw(UiDraw ui, PageRect rect, float scale, bool backed)
    {
        // UiEngine alone drives the lifecycle: the shell also draws this fallback during noninteractive closing motion.
        var (left, mid, right) = ModManagerPage.Columns(rect.Width, scale);
        var gap = ModManagerPage.ColumnGap * scale;
        var columns = new[] { new PageRect(rect.X, rect.Y, left, rect.Height),
            new PageRect(rect.X + left + gap, rect.Y, mid, rect.Height),
            new PageRect(rect.X + left + mid + 2 * gap, rect.Y, right, rect.Height) };
        for (var col = 0; col < 3; col++)
        {
            var r = columns[col];
            if (backed)
            {
                ui.DrawRect(UiLayer.Window, r.X, r.Y, r.Right, r.Bottom, GameColors.Night.WithAlpha((byte)(110 * GameColors.Backdrop)), 2 * scale);
                ui.DrawRect(UiLayer.Window, r.X, r.Y, r.Right, r.Bottom, GameColors.Tile.WithAlpha(GameColors.PanelAlpha), 2 * scale);
            }
            using var bg = ui.PushColor(UiColorSlot.ChildBg, backed ? Color.FromRgba(0x00000000) : GameColors.Tile.WithAlpha(115));
            using var pad = ui.PushVar(UiStyleVar.WindowPadding, 14 * scale, 12 * scale);
            using var spacing = ui.PushVar(UiStyleVar.ItemSpacing, 8 * scale, 4 * scale);
            ui.SetCursor(r.X - ui.Cursor.WindowX, r.Y - ui.Cursor.WindowY);
            if (ui.BeginChild("##commands.column." + col, r.Width, r.Height, UiChildFlags.NavFlattened | UiChildFlags.Padding))
            {
                if (col == 0) Groups(ui, scale);
                else if (col == 1) Results(ui, scale);
                else Details(ui, scale, backed);
            }
            ui.EndChild();
        }
    }
    private static void Groups(UiDraw ui, float scale)
    {
        Heading(ui, "commands.mods");
        var groups = CommandBrowserModel.Groups(Model.Reply);
        if (_mod is not null && !groups.Any(g => g.Id == _mod)) _mod = null;
        if (PlainRow(ui, "##commands.all", KilnText.T("commands.all") + " (" + (Model.Reply?.Commands.Length ?? 0) + ")", _mod is null, scale)) _mod = null;
        for (var i = 0; i < groups.Length; i++)
        {
            var g = groups[i];
            if (PlainRow(ui, "##commands.mod." + i, g.Name + " (" + g.Count + ")", _mod == g.Id, scale)) _mod = g.Id;
        }
    }
    private static void Heading(UiDraw ui, string key)
    {
        using (ui.PushColor(UiColorSlot.Text, GameColors.Gold.WithAlpha(210)))
            ui.Text(KilnText.T(key));
        ui.Separator();
    }

    // Keep all server text out of ImGui labels, and draw both lines inside one selection target.
    private static bool PlainRow(UiDraw ui, string id, string text, bool selected, float scale, string description = "")
    {
        var font = ui.Cursor.FontSize;
        var width = Math.Max(1, ui.Cursor.AvailWidth - 20 * scale);
        var nameHeight = ui.MeasureText(text, font, width).Height;
        var detailFont = font * 0.85f;
        var detailHeight = description.Length == 0 ? 0 : ui.MeasureText(description, detailFont, width).Height + 3 * scale;
        var height = nameHeight + detailHeight + 12 * scale;
        using var chosen = ui.PushColor(UiColorSlot.Header, GameColors.TileLight.WithAlpha(235));
        using var hover = ui.PushColor(UiColorSlot.HeaderHovered, GameColors.TileLight.WithAlpha(150));
        var clicked = ui.Selectable(id, selected, ui.Cursor.AvailWidth, height);
        var item = ui.LastItem;
        if (!item.Visible) return clicked;
        if (selected) ui.DrawRect(UiLayer.Window, item.MinX, item.MinY, item.MinX + 3 * scale, item.MaxY, GameColors.Gold);
        ui.DrawText(UiLayer.Window, item.MinX + 10 * scale, item.MinY + 6 * scale, text, GameColors.Text, font, width);
        if (description.Length != 0)
            ui.DrawText(UiLayer.Window, item.MinX + 10 * scale, item.MinY + 9 * scale + nameHeight,
                description, GameColors.Muted, detailFont, width);
        return clicked;
    }

    private static bool ActionButton(UiDraw ui, string label, bool enabled)
    {
        if (enabled) return ui.SmallButton(label);
        // No disabled-button scope in the current drawing interface; retain a noninteractive muted label.
        ui.TextDisabled(label);
        return false;
    }
    private static void Results(UiDraw ui, float scale)
    {
        Heading(ui, "commands.search");
        if ((ui.HeldMods & KeyMods.Ctrl) != 0 && ui.KeyPressed(UiKey.F)) ui.FocusKeyboardHere();
        ui.NextItemWidth(-1);
        ui.InputText("##commands.search", ref _search, 256);
        if (ui.LastItem.Active) _typingFrame = ui.FrameNumber;
        var now = Environment.TickCount64;
        var can = Model.CanRefresh(now);
        if (ActionButton(ui, KilnText.T(Model.Status == CommandIndexStatus.NoAnswer ? "commands.retry" : "commands.refresh"), can))
            Model.Refresh(now, Ask);
        ui.Separator();
        if (Model.Reply?.Truncated == true) ui.TextWrapped(KilnText.T("commands.truncated"));
        if (Model.Status != CommandIndexStatus.Ready)
        {
            ui.TextWrapped(KilnText.T(CommandBrowserModel.EmptyKey(Model.Status)));
            return;
        }
        var rows = CommandBrowserModel.Rows(Model.Reply, _mod, _search).ToArray();
        if (!rows.Any(c => c.Name == _selected)) _selected = rows.FirstOrDefault()?.Name;
        if (rows.Length == 0) ui.TextWrapped(KilnText.T("commands.empty.matches"));
        for (var i = 0; i < rows.Length; i++)
        {
            var c = rows[i];
            if (PlainRow(ui, "##commands.row." + i, CommandBrowserModel.RowText(c, Model.Reply!.Prefix), c.Name == _selected, scale, c.Description)) _selected = c.Name;
        }
    }
    private static void Details(UiDraw ui, float scale, bool backed)
    {
        if (Model.Status != CommandIndexStatus.Ready || Model.Reply is not { } reply ||
            reply.Commands.FirstOrDefault(c => c.Name == _selected) is not { } command) return;
        using (ui.FontSize(ui.Cursor.FontSize * 1.35f))
            ui.TextWrapped(reply.Prefix + command.Name);
        ui.TextWrapped(command.Description);
        if (command.Aliases.Length > 0)
        {
            Heading(ui, "commands.aliases");
            ui.TextWrapped(string.Join(", ", command.Aliases.Select(a => reply.Prefix + a)));
        }
        Heading(ui, "commands.usage");
        // Operation 2 with no candidates is safe while the menu owns input, and returns unavailable when completion
        // is disabled. This reads the effective native switch (including environment overrides), without a new ABI.
        var completion = UiNative.ChatCandidates(false, false);
        for (var i = 0; i < command.Usage.Length; i++)
        {
            var usage = command.Usage[i];
            using var id = ui.Id("usage." + i);
            ui.TextWrapped(reply.Prefix + usage);
            if (ui.SmallButton(KilnText.T("commands.copy")))
                Hud.Toast(KilnText.T(Copy(reply.Prefix, usage) ? "commands.copied" : "commands.copy_failed"));
            var enabled = completion && PendingCommandUse.LiteralPrefix(reply.Prefix, usage).Length > 0;
            ui.SameLine();
            if (ActionButton(ui, KilnText.T("commands.use"), enabled)
                && Pending.Prepare(reply.Prefix, usage, completion, Environment.TickCount64))
            {
                Ui.MenuOpen = false;
                if (backed) GamePageHost.Leave();
                Hud.Toast(KilnText.T("commands.open_chat"));
            }
            ui.Space(1, 5 * scale);
        }
        if (!completion || reply.Prefix != "/") ui.TextWrapped(KilnText.T("commands.use_disabled"));
        if (command.Arguments.Length > 0) Heading(ui, "commands.arguments");
        foreach (var a in command.Arguments)
        {
            var facts = new List<string> { "<" + a.Name + "> " + (a.Options.Length == 0 ? a.Kind : KilnText.T("commands.choice")) };
            if ((a.Flags & 1) != 0) facts.Add(KilnText.T("commands.optional"));
            if ((a.Flags & 2) != 0 && a.Kind != KilnText.T("commands.greedy")) facts.Add(KilnText.T("commands.greedy"));
            if (a.Default.Length > 0) facts.Add(KilnText.T("commands.default", ("value", a.Default)));
            ui.TextWrapped(string.Join(" · ", facts));
            if (a.Description.Length > 0) ui.TextWrapped(a.Description);
            foreach (var option in a.Options)
            {
                var pos = ui.Cursor;
                var size = ui.MeasureText(option);
                ui.DrawRect(UiLayer.Window, pos.ScreenX, pos.ScreenY, pos.ScreenX + size.Width + 12 * scale,
                    pos.ScreenY + size.Height + 6 * scale, GameColors.GoldDeep, 3 * scale);
                ui.Text(option);
                ui.Spacing();
            }
        }
    }
}
