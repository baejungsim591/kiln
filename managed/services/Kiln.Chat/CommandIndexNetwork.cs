// SPDX-License-Identifier: MIT
namespace Kiln;

/// <summary>On-demand player-scoped index. No dashboard permission metadata crosses this channel. Since 0.2.0-dev.32.24 a
/// reply with sensitive commands is preceded by message 3 (<see cref="CommandIndexSensitive"/>): their names, which the
/// client keeps out of its chat history and chat log.</summary>
internal static class CommandIndexNetwork
{
    internal const string ChannelName = "kiln:commands";
    private static readonly object Gate = new();
    private static NetChannel? _channel;
    private static bool _ticking;
    private static uint _nextId, _waiting;
    private static NetPeer? _expectedPeer;
    private static CommandIndexReply? _reply;
    private static CommandIndexSensitive? _sensitive;  // message 3 of the reply awaited, until that reply comes
    private static (EntityId Player, CommandIndexRequest Request, uint Session)? _local;
    private static readonly Dictionary<uint, long> Rates = new();
    internal static Func<(bool Hosting, EntityId Player, uint World)> LocalState = ReadLocalState;
    private static (bool, EntityId, uint) ReadLocalState() =>
        (Client.IsHosting && Client.HasLocalPlayer, Client.LocalPlayer, Client.ClientWorldSession);

    internal static void Start()
    {
        lock (Gate)
        {
            if (_channel is not null || !Network.Available) return;
            var owner = ModContext.CurrentMod;
            ModContext.CurrentMod = null;
            try
            {
                _channel = Network.Channel(ChannelName, "1", required: false, maxMessageBytes: CommandIndexProtocol.MaxBytes)
                    .Register<CommandIndexRequest>(1, CommandIndexRequest.Encode, CommandIndexRequest.Decode,
                        (m, ctx) => Request(ctx.Player, m, ctx.Sender), NetDirection.ToServer)
                    .Register<CommandIndexReply>(2, CommandIndexReply.Encode, CommandIndexReply.Decode,
                        (m, ctx) => Receive(m, ctx.Sender), NetDirection.ToClient)
                    .Register<CommandIndexSensitive>(CommandIndexSensitive.MessageId, CommandIndexSensitive.Encode,
                        CommandIndexSensitive.Decode, (m, ctx) => ReceiveSensitive(m, ctx.Sender), NetDirection.ToClient);
            }
            catch (Exception e)
            {
                Backend.Current.Log(0, LogLevel.Warn, "command index channel unavailable: " + e.GetType().Name);
            }
            finally { ModContext.CurrentMod = owner; }
        }
    }
    internal static void StartServer()
    {
        if (_ticking) return;
        _ticking = true;
        ServiceTick.Add("kiln command index", (in TickInfo _) => { Start(); DrainLocal(); });
        Start();
    }
    internal static uint Ask()
    {
        Start();
        lock (Gate)
        {
            var state = LocalState();
            var host = state.Hosting && !state.Player.IsNone;
            var server = Network.Server;
            if (!host && (server is not { State: NetPeerState.Ready } || !server.HasChannel(ChannelName))) return 0;
            do { _nextId++; } while (_nextId == 0);
            _waiting = _nextId;
            _reply = null;
            _sensitive = null;
            _expectedPeer = host ? null : server;
            var request = new CommandIndexRequest(_waiting);
            if (host) _local = (state.Player, request, state.World);
            else if (_channel?.SendToServer(request) != true) { _waiting = 0; return 0; }
            return _waiting;
        }
    }
    internal static void Clear()
    {
        lock (Gate) { _waiting = 0; _expectedPeer = null; _reply = null; _sensitive = null; _local = null; }
    }
    internal static void Receive(CommandIndexReply reply, NetPeer? peer)
    {
        lock (Gate)
        {
            if (_waiting == 0 || reply.Id != _waiting || !ReferenceEquals(peer, _expectedPeer)) return;
            // a remote reply's sensitive names came just before it (message 3); a hosted world's reply has them already
            if (peer is not null)
                reply = _sensitive is { } s && s.Id == reply.Id
                    ? reply with { Sensitive = s.Names, SensitiveOverflow = s.Overflow }
                    : reply with { Sensitive = [], SensitiveOverflow = false };
            _sensitive = null;
            _reply = reply;
        }
    }
    internal static void ReceiveSensitive(CommandIndexSensitive message, NetPeer? peer)
    {
        lock (Gate)
            if (_waiting != 0 && message.Id == _waiting && peer is not null && ReferenceEquals(peer, _expectedPeer)) _sensitive = message;
    }
    internal static bool TakeReply(out CommandIndexReply reply)
    {
        lock (Gate)
        {
            reply = _reply!; _reply = null;
            if (reply is null) return false;
            _waiting = 0;
            return true;
        }
    }
    internal static void DrainLocal()
    {
        lock (Gate)
        {
            if (_local is not { } local) return;
            _local = null;
            var state = LocalState();
            if (!state.Hosting || state.World != local.Session || state.Player != local.Player) return;
            Request(local.Player, local.Request, null);
        }
    }
    private static void Request(EntityId player, CommandIndexRequest request, NetPeer? peer)
    {
        var reply = Build(player, request, peer?.Id ?? uint.MaxValue, Environment.TickCount64);
        if (reply is null) return;
        if (peer is null) Receive(reply, null);
        else
        {
            if (reply.Sensitive.Length > 0 || reply.SensitiveOverflow)
                _channel?.SendTo(peer, new CommandIndexSensitive(reply.Id, reply.Sensitive, reply.SensitiveOverflow));
            _channel?.SendTo(peer, reply);
        }
    }
    internal static CommandIndexReply? Build(EntityId player, CommandIndexRequest request, uint peer, long now)
    {
        if (player.IsNone) return null;
        lock (Gate)
        {
            foreach (var key in Rates.Where(p => now - p.Value >= 2000).Select(p => p.Key).ToArray()) Rates.Remove(key);
            if (Rates.ContainsKey(peer) || Rates.Count >= 256) return null;
            Rates[peer] = now;
        }
        var source = CommandSource.ForPlayer(player);
        var truncated = false;
        var prefix = CommandIndexProtocol.Shorten(Commands.Prefix, 8, ref truncated);
        var size = 7 + CommandIndexProtocol.TextSize(prefix, 8);
        var entries = new List<CommandIndexEntry>();
        foreach (var command in Commands.List(source).OrderBy(c => c.Name, StringComparer.Ordinal))
        {
            var entry = Entry(command, source, ref truncated);
            var length = CommandIndexProtocol.Size(entry);
            if (entries.Count == 512 || size + length > CommandIndexProtocol.MaxBytes) { truncated = true; break; }
            entries.Add(entry); size += length;
        }
        var (sensitive, overflow) = SensitiveNames(source);
        return new(request.Id, truncated, prefix, entries.ToArray()) { Sensitive = sensitive, SensitiveOverflow = overflow };
    }
    /// <summary>The names and aliases of the sensitive commands <paramref name="source"/> may use (all of them, whatever the
    /// index's own budget left out), sorted, at most 512; a name message 3 cannot carry is left out. Overflow: there were
    /// more (the client then treats every command line as sensitive).</summary>
    internal static (string[] Names, bool Overflow) SensitiveNames(CommandSource source)
    {
        var all = Commands.List(source).Where(c => c.Sensitive)
            .SelectMany(c => new[] { c.Name }.Concat(c.Aliases))
            .Where(CommandIndexSensitive.Valid).Distinct(StringComparer.Ordinal).Order(StringComparer.Ordinal)
            .Take(CommandIndexSensitive.MaxNames + 1).ToArray();
        return all.Length > CommandIndexSensitive.MaxNames ? (all[..CommandIndexSensitive.MaxNames], true) : (all, false);
    }
    internal static CommandIndexEntry Entry(CommandInfo c, CommandSource source, ref bool truncated)
    {
        // Local helpers carry the truncation bit across all capped metadata, not just whole commands.
        var cut = false;
        string Text(string? text, int max) => CommandIndexProtocol.Shorten(text, max, ref cut);
        string[] Texts(IEnumerable<string> values, int count, int max)
        {
            var result = values.Take(count + 1).ToArray();
            cut |= result.Length > count;
            return result.Take(count).Select(v => Text(v, max)).ToArray();
        }
        // Usage is actionable (Copy/Use). Omit a line that cannot be transmitted
        // intact rather than turning a truncated literal into a different command.
        string[] Usage(IEnumerable<string> values)
        {
            var result = new List<string>();
            foreach (var value in values)
            {
                if (result.Count == 12) { cut = true; break; }
                var safe = Text(value, 256);
                if (safe == value) result.Add(value);
            }
            return result.ToArray();
        }
        var args = new List<CommandIndexArgument>();
        void Walk(CommandNode node, bool optional)
        {
            if (!CommandTree.Permitted(source, node)) return;
            if (node is ArgumentNode a)
            {
                if (args.Count == 16) { cut = true; return; }
                var options = a.Type.ToJson()["options"]?.AsArray().Select(o => o?.GetValue<string>() ?? "") ?? [];
                args.Add(new(Text(a.Name, 48), Text(a.Type.Describe(), 128), Text(a.Description, 256),
                    (byte)((optional ? 1 : 0) | (a.Type.Tokens == 0 ? 2 : 0)),
                    Text(a.HasDefault ? ArgumentNode.DefaultJson(a.Default)?.ToString() : "", 64), Texts(options, 32, 48)));
            }
            foreach (var child in node.Children) Walk(child, node.Executable);
        }
        if (c.Tree is { } tree) Walk(tree, false);
        var entry = new CommandIndexEntry(Text(c.Name, 48), Texts(c.Aliases, 8, 48), Text(c.Description, 256),
            Text(c.Owner, 64), Text(Commands.OwnerDisplayName(c), 64),
            Usage(c.Tree is { } root ? CommandTree.Usage(root, source) : c.UsageLines), args.ToArray());
        truncated |= cut;
        return entry;
    }
    internal static void ResetForTests()
    {
        Clear();
        lock (Gate)
        {
            Rates.Clear();
            _sensitive = null;
            _channel?.Dispose();  // a test's loopback engine: the next one opens its own
            _channel = null;
        }
        LocalState = ReadLocalState;
    }
}
