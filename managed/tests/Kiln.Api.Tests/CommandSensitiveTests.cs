// SPDX-License-Identifier: MIT
// Sensitive commands (GitHub #44 leftovers, 0.2.0-dev.32.24): a mod marks a command that takes a secret
// (CommandRegistration.Sensitive(), [Command(Sensitive = true)]); the server lists the names and aliases of those the
// player may use with its command list (kiln:commands message 3, just before the reply, which is unchanged v1), so the
// player's Kiln client keeps no line of them. Message 3's codec, the registration, the server's list, the loopback, an
// older client (no handler for message 3: dropped unread, the reply still read) and an older server (no message 3: none).
using Xunit;

namespace Kiln.Api.Tests;

public sealed class CommandSensitiveTests : KilnTest
{
    private static readonly Player Admin = new() { Entity = new(21), Name = "Admin", SteamId = 76561190000000021,
        State = PlayerState.InGame, Permissions = PlayerPermissions.KickBan | PlayerPermissions.EditWorld, PermissionsKnown = true };
    private static readonly Player Guest = new() { Entity = new(22), Name = "Guest", SteamId = 76561190000000022,
        State = PlayerState.InGame, Permissions = PlayerPermissions.EditWorld, PermissionsKnown = true };

    public sealed class VaultCommands
    {
        [Command("vault open", Description = "Open the vault")]
        public string Open(int pin) => "open " + pin;

        [Command("vault close", Sensitive = true)]
        public string Close() => "closed";

        [Command("weather")]
        public string Weather() => "sunny";
    }

    public CommandSensitiveTests()
    {
        Permissions.FindPlayer = id => id == Admin.Entity ? Admin : id == Guest.Entity ? Guest : null;
        Permissions.FindPlayerBySteamId = id => id == Admin.SteamId ? Admin : id == Guest.SteamId ? Guest : null;
        Permissions.Register("kiln.command.help", PermissionLevel.Everyone);
        CommandIndexNetwork.ResetForTests();
    }

    public override void Dispose()
    {
        CommandIndexNetwork.ResetForTests();
        base.Dispose();
    }

    private static byte[] Encode(CommandIndexSensitive m)
    {
        var w = new NetWriter();
        CommandIndexSensitive.Encode(m, w);
        return w.ToArray();
    }

    private static CommandIndexSensitive Decode(byte[] data)
    {
        var r = new NetReader(data);
        return CommandIndexSensitive.Decode(ref r);
    }

    [Fact]
    public void A_registration_marks_its_command_sensitive_and_the_attribute_marks_the_whole_command()
    {
        CommandRegistration? login = null, plain = null, typed = null;
        IReadOnlyList<CommandRegistration> declared = [];
        As(NewMod("auth"), () =>
        {
            login = Commands.Register("login", _ => { }, usage: "<password>", aliases: ["li"]);
            plain = Commands.Register("home", _ => { });
            typed = Commands.Register(Commands.Literal("pin").Then(Commands.Argument("code", Arg.Word()).Executes(_ => { })));
            declared = Commands.RegisterAll(new VaultCommands());
        });
        Assert.False(login!.Info.Sensitive);
        Assert.Same(login, login.Sensitive());  // fluent: returns the registration
        Assert.True(login.Info.Sensitive);
        Assert.False(plain!.Info.Sensitive);
        Assert.True(typed!.Sensitive().Info.Sensitive);
        Assert.True(declared.Single(r => r.Info.Name == "vault").Info.Sensitive);  // on one method: the whole command
        Assert.False(declared.Single(r => r.Info.Name == "weather").Info.Sensitive);
        Assert.True(Commands.Find("login")!.Sensitive);
        Assert.True(Commands.Find("li")!.Sensitive);  // the same command by its alias
    }

    [Fact]
    public void The_server_lists_the_names_and_aliases_of_sensitive_commands_the_player_may_use()
    {
        As(NewMod("auth"), () =>
        {
            Commands.Register("login", _ => { }, usage: "<password>", aliases: ["li", "signin"]).Sensitive();
            Commands.Register("setadminpw", _ => { }, CommandPermission.Admin).Sensitive();
            Commands.Register("home", _ => { });
        });
        var guest = CommandIndexNetwork.Build(Guest.Entity, new(5), 1, 0)!;
        Assert.Equal(["li", "login", "signin"], guest.Sensitive);  // no admin command for a guest, not even its name
        var admin = CommandIndexNetwork.Build(Admin.Entity, new(6), 2, 0)!;
        Assert.Equal(["li", "login", "setadminpw", "signin"], admin.Sensitive);
        Assert.DoesNotContain(CommandIndexNetwork.Build(Guest.Entity, new(7), 3, 0)!.Commands, c => c.Name == "setadminpw");
        // message 2 itself is v1, byte for byte: the names are not in it
        var w = new NetWriter();
        CommandIndexReply.Encode(guest, w);
        var r = new NetReader(w.WrittenSpan);
        var decoded = CommandIndexReply.Decode(ref r);
        Assert.Empty(decoded.Sensitive);
        Assert.Equal(guest.Commands.Length, decoded.Commands.Length);
    }

    [Fact]
    public void Message_3_round_trips_and_refuses_what_it_cannot_carry()
    {
        var m = new CommandIndexSensitive(9, ["login", "/secretset", "café"]);
        var bytes = Encode(m);
        var back = Decode(bytes);
        Assert.Equal(9u, back.Id);
        Assert.Equal(m.Names, back.Names);
        Assert.Equal(bytes, Encode(back));
        Assert.Empty(Decode(Encode(new CommandIndexSensitive(1, []))).Names);
        Assert.Equal(m.Names, Decode([.. bytes, 0, 0, 0]).Names);  // the game transport's frame padding
        Assert.Throws<NetFormatException>(() => Decode([.. bytes, 1]));
        Assert.Throws<NetFormatException>(() => Decode([.. bytes, 0, 0, 0, 0]));
        Assert.Throws<NetFormatException>(() => Decode(bytes[..^1]));
        Assert.Throws<NetFormatException>(() => Encode(new CommandIndexSensitive(1, ["two words"])));
        Assert.Throws<NetFormatException>(() => Encode(new CommandIndexSensitive(1, [""])));
        Assert.Throws<NetFormatException>(() => Encode(new CommandIndexSensitive(1, [new string('a', 49)])));
        Assert.Throws<NetFormatException>(() => Encode(new CommandIndexSensitive(1, Enumerable.Repeat("a", 513).ToArray())));
        // a decoder never takes what the encoder refuses
        var spaced = new NetWriter().UInt32(1).UInt16(1).String("two words").ToArray();
        Assert.Throws<NetFormatException>(() => Decode(spaced));
        var many = new NetWriter().UInt32(1).UInt16(513).ToArray();
        Assert.Throws<NetFormatException>(() => Decode(many));
        Assert.False(CommandIndexSensitive.Valid("tab\tname"));
        Assert.True(CommandIndexSensitive.Valid(new string('a', 48)));
    }

    // Review 12-06 (chat-extras-fix; work-ac's decision): message 3 keeps its 512-name bound. Past it the server sends the
    // first 512 and sets the overflow flag, bit 15 of the count (v1's layout: a reader without the flag sees a count over
    // 512 and refuses the message whole); the client then treats every line after the server's prefix as sensitive.
    [Fact]
    public void Past_512_sensitive_names_the_server_sends_the_first_512_and_the_overflow_flag()
    {
        As(NewMod("auth"), () =>
        {
            for (var i = 0; i < 256; i++) Commands.Register($"pin{i:D3}", _ => { }, aliases: [$"p{i:D3}"]).Sensitive();
        });
        // an admin-only one: counted for the admin, not for a guest (who never learns its name)
        As(NewMod("staff"), () => Commands.Register("staffpw", _ => { }, CommandPermission.Admin).Sensitive());
        var exactly = CommandIndexNetwork.Build(Guest.Entity, new(5), 1, 0)!;
        Assert.Equal(512, exactly.Sensitive.Length);
        Assert.False(exactly.SensitiveOverflow);  // 512 fit: no flag
        var admin = CommandIndexNetwork.Build(Admin.Entity, new(6), 2, 0)!;
        Assert.True(admin.SensitiveOverflow);
        Assert.Equal(512, admin.Sensitive.Length);
        As(NewMod("more"), () => Commands.Register("zzpin", _ => { }).Sensitive());
        var over = CommandIndexNetwork.Build(Guest.Entity, new(7), 3, 0)!;
        Assert.True(over.SensitiveOverflow);
        Assert.Equal(exactly.Sensitive, over.Sensitive);  // the first 512 in order; "zzpin" is past them
    }

    [Fact]
    public void Message_3s_overflow_flag_is_bit_15_of_the_count()
    {
        var bytes = Encode(new CommandIndexSensitive(9, ["login"], Overflow: true));
        Assert.Equal(new NetWriter().UInt32(9).UInt16(0x8001).String("login").ToArray(), bytes);
        var back = Decode(bytes);
        Assert.True(back.Overflow);
        Assert.Equal(["login"], back.Names);
        Assert.False(Decode(Encode(new CommandIndexSensitive(9, ["login"]))).Overflow);
        Assert.True(Decode([.. bytes, 0, 0]).Overflow);  // frame padding, as before
        // the flag alone (no names) is valid; a count over 512 is still refused with it
        Assert.True(Decode(new NetWriter().UInt32(1).UInt16(0x8000).ToArray()).Overflow);
        Assert.Throws<NetFormatException>(() => Decode(new NetWriter().UInt32(1).UInt16(0x8000 | 513).ToArray()));
        // v1's rule without the flag: bit 15 reads as a count over 512, the message is refused whole (never half-read)
        Assert.Throws<NetFormatException>(() => CommandIndexProtocol.Count(0x8001, CommandIndexSensitive.MaxNames));
    }
}
