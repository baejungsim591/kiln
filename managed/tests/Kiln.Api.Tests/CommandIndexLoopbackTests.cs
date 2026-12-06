// SPDX-License-Identifier: MIT
// kiln:commands (PR #169, kiln#44) through Kiln.Network's real engine over a loopback, one engine in both roles (as
// Kiln.Network.Tests' ChannelReadyTests): a dedicated server's player gets the list the server builds from that player's
// own permissions (the peer's player, CommandSource.ForPlayer), with arguments only from the branches they may use, also
// when the answer is fragmented to its 64 KiB budget; a server whose channel table has no kiln:commands (an older Kiln) is
// never asked, whatever the client calls; a hosted world answers on its own server tick with nothing on the wire.
using System.Text;
using Xunit;

namespace Kiln.Api.Tests;

public sealed class CommandIndexLoopbackTests : KilnTest
{
    private static readonly Player Admin = new() { Entity = new(11), Name = "Admin", SteamId = 76561190000000011,
        State = PlayerState.InGame, Permissions = PlayerPermissions.KickBan | PlayerPermissions.EditWorld, PermissionsKnown = true };
    private static readonly Player Guest = new() { Entity = new(12), Name = "Guest", SteamId = 76561190000000012,
        State = PlayerState.InGame, Permissions = PlayerPermissions.EditWorld, PermissionsKnown = true };

    /// <summary>The loopback: what the client sends reaches the server as <see cref="Peer"/>'s, what the server sends to that
    /// peer reaches the client; the peer's player entity is <see cref="Entity"/> (a dedicated server's player: 0x81).</summary>
    private sealed class Loop : INetTransport
    {
        public uint Peer = 0x81;
        public uint Entity;
        public readonly Queue<(uint From, byte[] Frame)> Inbox = new();
        public readonly List<(uint To, byte[] Frame)> Sent = [];

        public int Send(uint to, byte[] frame)
        {
            Sent.Add((to, frame));
            if (to == NetNative.PeerServer) Inbox.Enqueue((Peer, frame));
            else if (to == Peer) Inbox.Enqueue((NetNative.PeerServer, frame));
            return NetNative.Ok;
        }

        public NetNative.Status Status() => new() { Roles = NetNative.RoleServer | NetNative.RoleClient, MaxFrame = 1200 };
        public NetNative.PeerInfo? Info(uint p) => new NetNative.PeerInfo
            { Peer = p, Flags = p == Peer ? NetNative.PeerProved | NetNative.PeerHasPlayer : 0, Entity = p == Peer ? Entity : 0 };
        public int Kick(uint p, uint reason) => NetNative.Ok;

        public void Pump()
        {
            for (var i = 0; i < 64 && Inbox.Count > 0; i++)
                while (Inbox.TryDequeue(out var f)) NetEngine.OnFrame(f.From, f.Frame);
        }
    }

    private sealed class Gate : NetAdmission.IGate
    {
        public int Set(uint mode) => NetNative.Ok;
        public int Release(uint peer) => NetNative.Ok;
        public NetNative.GateInfo Read() => new() { Caps = NetNative.GateCanHold | NetAdmission.GateCanHoldAll, Mode = uint.MaxValue };
        public int Kick(uint peer, uint reason) => NetNative.Ok;
    }

    private readonly Loop _loop = new();
    private readonly bool _modsLoaded = Lifecycle.ModsLoaded;

    public CommandIndexLoopbackTests()
    {
        Permissions.FindPlayer = id => id == Admin.Entity ? Admin : id == Guest.Entity ? Guest : null;
        Permissions.FindPlayerBySteamId = id => id == Admin.SteamId ? Admin : id == Guest.SteamId ? Guest : null;
        Permissions.Register("kiln.command.help", PermissionLevel.Everyone);
        NetNative.TestTransport = _loop;
        NetEngine.TestServerRole = true;
        NetEngine.TestHosting = false;  // a dedicated server's player (the hosted world's own path is the last test)
        NetAdmission.ResetForTests();
        NetAdmission.TestGate = new Gate();
        Lifecycle.ModsLoaded = true;
        CommandIndexNetwork.ResetForTests();
        CommandIndexNetwork.LocalState = () => (false, EntityId.None, 1);
        As(NewMod("browser"), () =>
        {
            Commands.Register(Commands.Literal("staff").Alias("staffalias").Describe("Staff tools").Executes(_ => { }), CommandPermission.Admin);
            Commands.Register(Commands.Literal("zone")
                .Then(Commands.Literal("create").Then(Commands.Argument("amount", Arg.Int(1, 1000)).Executes(_ => { })))
                .Then(Commands.Literal("delete").Requires(CommandPermission.Console, "browser.hidden.node")
                    .Then(Commands.Argument("secretarg", Arg.Word()).Describe("secret description").Executes(_ => { }))), CommandPermission.Everyone);
        });
    }

    public override void Dispose()
    {
        CommandIndexNetwork.ResetForTests();
        NetEngine.OnPeer(NetNative.PeerServer, false);
        NetEngine.OnPeer(_loop.Peer, false);
        NetEngine.TestHosting = null;
        NetAdmission.ResetForTests();
        NetAdmission.TestGate = null;
        NetEngine.UseConfigForTests(new NetworkConfig());
        NetNative.TestTransport = null;
        NetEngine.TestServerRole = null;
        Lifecycle.ModsLoaded = _modsLoaded;
        base.Dispose();
    }

    // The player's game joins: its peer on the server (with its player), the server link on the client, both handshakes done.
    private NetPeer Join(Player who)
    {
        _loop.Entity = (uint)who.Entity.Value;
        NetEngine.OnPeer(_loop.Peer, true);
        var p = NetEngine.ServerPeers().Single(x => x.Id == _loop.Peer);
        NetEngine.RefreshInfo(p);
        NetEngine.OnPeer(NetNative.PeerServer, true);
        NetEngine.ServerLink!.NextHelloAt = DateTime.UtcNow.AddSeconds(-1);
        for (var frame = 0; frame < 3; frame++)
        {
            NetEngine.ClientUiFrame();
            _loop.Pump();
        }
        Assert.Equal(NetPeerState.Ready, p.State);
        Assert.Equal(NetPeerState.Ready, NetEngine.ServerLink!.State);
        Assert.Equal(who.Entity, p.Player);
        return p;
    }

    // The frames that carried kiln:commands' messages (anything sent once the handshakes were done) as one text, to look for
    // what must never cross.
    private string WireSince(int sent) => string.Concat(_loop.Sent.Skip(sent).Select(f => Encoding.UTF8.GetString(f.Frame)));

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public void A_dedicated_servers_player_gets_what_their_own_permissions_allow(bool admin)
    {
        var who = admin ? Admin : Guest;
        CommandIndexNetwork.Start();  // opened before the join, as UiEngine and the server console open it
        Join(who);
        Assert.True(NetEngine.ServerLink!.HasChannel(CommandIndexNetwork.ChannelName));
        var sent = _loop.Sent.Count;
        var id = CommandIndexNetwork.Ask();
        Assert.NotEqual(0u, id);
        Assert.False(CommandIndexNetwork.TakeReply(out _));  // asked, not answered: the server has not had it yet
        _loop.Pump();  // the request to the server (its handler on the tick thread), the reply back to the client
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        Assert.Equal(id, reply.Id);
        var staff = reply.Commands.SingleOrDefault(c => c.Name == "staff");
        if (admin) Assert.Equal(["staffalias"], staff!.Aliases);
        else Assert.Null(staff);  // an admin command: a guest never sees it, nor its alias
        var zone = Assert.Single(reply.Commands, c => c.Name == "zone");
        Assert.Equal(["zone create <amount>"], zone.Usage);  // the Console branch is no one's over chat, its usage line absent
        Assert.Equal(["amount"], zone.Arguments.Select(a => a.Name));  // arguments only from branches this player may use
        Assert.Equal("Kiln", reply.Commands.Single(c => c.Name == "help").ModName);
        var wire = WireSince(sent);
        Assert.DoesNotContain("secretarg", wire);
        Assert.DoesNotContain("secret description", wire);
        Assert.DoesNotContain("browser.hidden.node", wire);
        Assert.DoesNotContain("permission", wire);
        Assert.Equal(admin, wire.Contains("staffalias", StringComparison.Ordinal));
    }

    [Fact]
    public void A_node_granted_to_that_player_by_name_adds_that_branch_for_them_only()
    {
        Permissions.SetPlayerNode(Guest.SteamId, "browser.hidden.node", true);
        CommandIndexNetwork.Start();
        Join(Guest);
        CommandIndexNetwork.Ask();
        _loop.Pump();
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        var zone = reply.Commands.Single(c => c.Name == "zone");
        Assert.Contains("zone delete <secretarg>", zone.Usage);
        Assert.Contains(zone.Arguments, a => a.Name == "secretarg" && a.Description == "secret description");
    }

    [Fact]
    public void A_full_list_crosses_in_fragments_within_its_64_KiB_budget()
    {
        As(NewMod("big"), () =>
        {
            for (var i = 0; i < 400; i++)
                Commands.Register("cmd" + i.ToString("D3"), _ => { }, CommandPermission.Everyone, "<value>", new string('d', 200) + i);
        });
        CommandIndexNetwork.Start();
        Join(Guest);
        var sent = _loop.Sent.Count;
        var id = CommandIndexNetwork.Ask();
        _loop.Pump();
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        Assert.Equal(id, reply.Id);
        Assert.True(reply.Truncated);  // 400 such commands are more than 64 KiB: cut, and said so
        Assert.InRange(reply.Commands.Length, 100, 399);
        var toClient = _loop.Sent.Skip(sent).Where(f => f.To == _loop.Peer).ToList();
        Assert.True(toClient.Count > 40, $"{toClient.Count} frames");  // 1200-byte frames: the engine fragmented and joined it
        Assert.All(toClient, f => Assert.True(f.Frame.Length <= 1200));
        Assert.InRange(toClient.Sum(f => f.Frame.Length), 60_000, 80_000);
    }

    [Fact]
    public void A_server_without_kiln_commands_is_never_asked()
    {
        Join(Guest);  // the server's channel table at the WELCOME has no kiln:commands: what an older Kiln server sends
        CommandIndexNetwork.Start();  // only this game has it
        var server = NetEngine.ServerLink!;
        Assert.Equal(NetPeerState.Ready, server.State);
        Assert.False(server.HasChannel(CommandIndexNetwork.ChannelName));
        var sent = _loop.Sent.Count;
        for (var i = 0; i < 50; i++) Assert.Equal(0u, CommandIndexNetwork.Ask());  // the browser says "doesn't share" and asks nothing
        Assert.Equal(sent, _loop.Sent.Count);  // not one frame
        Assert.False(CommandIndexNetwork.TakeReply(out _));
    }

    [Fact]
    public void A_vanilla_or_still_joining_server_is_never_asked()
    {
        CommandIndexNetwork.Start();
        NetEngine.OnPeer(NetNative.PeerServer, true);  // the game's connection, no Kiln handshake yet
        Assert.NotEqual(NetPeerState.Ready, NetEngine.ServerLink!.State);
        var sent = _loop.Sent.Count;
        Assert.Equal(0u, CommandIndexNetwork.Ask());
        Assert.Equal(sent, _loop.Sent.Count);
    }

    // #44 leftovers (0.2.0-dev.32.25): the sensitive commands' names cross as message 3, just before the reply.
    private void SensitiveCommands() => As(NewMod("auth"), () =>
    {
        Commands.Register("login", _ => { }, usage: "<password>", aliases: ["signin"]).Sensitive();
        Commands.Register("staffpw", _ => { }, CommandPermission.Admin).Sensitive();
    });

    [Theory]
    [InlineData(true)]
    [InlineData(false)]
    public void A_remote_reply_carries_the_sensitive_names_sent_just_before_it(bool admin)
    {
        SensitiveCommands();
        CommandIndexNetwork.Start();
        Join(admin ? Admin : Guest);
        var sent = _loop.Sent.Count;
        var id = CommandIndexNetwork.Ask();
        _loop.Pump();
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        Assert.Equal(id, reply.Id);
        Assert.Equal(admin ? ["login", "signin", "staffpw"] : ["login", "signin"], reply.Sensitive);
        Assert.Equal(admin, WireSince(sent).Contains("staffpw", StringComparison.Ordinal));  // a guest never gets its name
    }

    [Fact]
    public void Past_512_sensitive_names_the_remote_reply_carries_the_first_512_and_the_overflow_flag()
    {
        As(NewMod("auth"), () =>
        {
            for (var i = 0; i < 257; i++) Commands.Register($"pin{i:D3}", _ => { }, aliases: [$"p{i:D3}"]).Sensitive();
        });
        CommandIndexNetwork.Start();
        Join(Guest);
        var id = CommandIndexNetwork.Ask();
        _loop.Pump();
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        Assert.Equal(id, reply.Id);
        Assert.Equal(512, reply.Sensitive.Length);
        Assert.True(reply.SensitiveOverflow);
        // the next reply without the flag does not keep it
        id = CommandIndexNetwork.Ask();
        CommandIndexNetwork.ReceiveSensitive(new CommandIndexSensitive(id, ["login"]), NetEngine.ServerLink);
        CommandIndexNetwork.Receive(new CommandIndexReply(id, false, "/", []), NetEngine.ServerLink);
        Assert.True(CommandIndexNetwork.TakeReply(out reply));
        Assert.False(reply.SensitiveOverflow);
    }

    [Fact]
    public void A_server_with_no_sensitive_command_sends_no_message_3()
    {
        CommandIndexNetwork.Start();
        Join(Guest);
        var channel = NetEngine.AllChannels().Single(c => c.Name == CommandIndexNetwork.ChannelName);
        CommandIndexNetwork.Ask();
        _loop.Pump();
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        Assert.Empty(reply.Sensitive);
        Assert.Equal(2, channel.MessagesIn);  // the request and the reply, nothing else
    }

    [Fact]
    public void An_older_client_drops_message_3_unread_and_still_reads_the_reply()
    {
        SensitiveCommands();
        CommandIndexNetwork.Start();
        Join(Guest);
        // a client from before 0.2.0-dev.32.25: its kiln:commands has messages 1 and 2 only (the server still sends 3)
        var channel = NetEngine.AllChannels().Single(c => c.Name == CommandIndexNetwork.ChannelName);
        lock (NetEngine.Lock) Assert.True(channel.ById.Remove(CommandIndexSensitive.MessageId));
        var id = CommandIndexNetwork.Ask();
        _loop.Pump();
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        Assert.Equal(id, reply.Id);
        Assert.Contains(reply.Commands, c => c.Name == "login");  // v1's reply, read as before
        Assert.Empty(reply.Sensitive);
        Assert.Equal(0, channel.DecodeErrors);
        Assert.Equal(NetPeerState.Ready, NetEngine.ServerLink!.State);
    }

    [Fact]
    public void An_older_server_sends_no_message_3_and_a_stray_one_never_attaches()
    {
        CommandIndexNetwork.Start();
        Join(Guest);
        var server = NetEngine.ServerLink!;
        // what a server from before 0.2.0-dev.32.25 sends: the reply alone
        var id = CommandIndexNetwork.Ask();
        CommandIndexNetwork.Receive(new CommandIndexReply(id, false, "/", []), server);
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        Assert.Empty(reply.Sensitive);
        // names for another request, or from another link, never attach
        id = CommandIndexNetwork.Ask();
        CommandIndexNetwork.ReceiveSensitive(new CommandIndexSensitive(id + 1, ["login"]), server);
        CommandIndexNetwork.ReceiveSensitive(new CommandIndexSensitive(id, ["login"]), null);
        CommandIndexNetwork.Receive(new CommandIndexReply(id, false, "/", []), server);
        Assert.True(CommandIndexNetwork.TakeReply(out reply));
        Assert.Empty(reply.Sensitive);
        // a reply's own names do not outlive it
        id = CommandIndexNetwork.Ask();
        CommandIndexNetwork.ReceiveSensitive(new CommandIndexSensitive(id, ["login"]), server);
        CommandIndexNetwork.Receive(new CommandIndexReply(id, false, "/", []), server);
        Assert.True(CommandIndexNetwork.TakeReply(out reply));
        Assert.Equal(["login"], reply.Sensitive);
        id = CommandIndexNetwork.Ask();
        CommandIndexNetwork.Receive(new CommandIndexReply(id, false, "/", []), server);
        Assert.True(CommandIndexNetwork.TakeReply(out reply));
        Assert.Empty(reply.Sensitive);
    }

    [Fact]
    public void A_hosted_world_answers_on_its_own_server_tick_with_nothing_on_the_wire()
    {
        SensitiveCommands();
        NetEngine.TestHosting = true;
        _loop.Peer = 0x80;  // the hosting player's own game
        CommandIndexNetwork.Start();
        Join(Guest);
        CommandIndexNetwork.LocalState = () => (true, Guest.Entity, 1);
        var sent = _loop.Sent.Count;
        var id = CommandIndexNetwork.Ask();
        Assert.NotEqual(0u, id);
        Assert.Equal(sent, _loop.Sent.Count);  // the local queue, not the game's connection
        Assert.False(CommandIndexNetwork.TakeReply(out _));
        CommandIndexNetwork.DrainLocal();  // the server tick ("kiln command index")
        Assert.True(CommandIndexNetwork.TakeReply(out var reply));
        Assert.Equal(id, reply.Id);
        Assert.DoesNotContain(reply.Commands, c => c.Name == "staff");  // the local player's own permissions
        Assert.Equal(["login", "signin"], reply.Sensitive);  // the sensitive names without message 3
        Assert.Equal(sent, _loop.Sent.Count);
    }
}
