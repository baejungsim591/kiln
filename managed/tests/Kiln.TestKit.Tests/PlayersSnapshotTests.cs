// SPDX-License-Identifier: MIT
// perf-repeat-324b: Players.All is converted once per kiln.players snapshot, and Kiln.Skills keeps the holder of each player
// in game (GameShadow.Tick each step, Maintain per tree). These tests pin what both answered before the caches (every
// change reaches the next read: a scan, a join, a leave, a move, a slot taken by someone else, a character id that arrives or
// changes, the service switched off and on, the next harness) and count the repeated reads that are gone.
using System.Reflection;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Xunit;

namespace Kiln.TestKit.Tests;

public sealed class PlayersSnapshotTests
{
    private const ulong AdaSteam = 76561198000000001, BobSteam = 76561198000000002;

    private static (string Name, uint Entity, ulong Steam, WorldPosition? Position)[] Rows(IReadOnlyList<Player> all) =>
        all.Select(p => (p.Name, p.Entity.Value, p.SteamId, p.Position)).ToArray();

    [Fact]
    public void All_follows_every_change_of_the_snapshot_and_reads_the_native_list_once_per_snapshot()
    {
        using var kiln = new KilnHarness();
        kiln.Boot();
        var ada = kiln.Players.Join("Ada", AdaSteam, position: new WorldPosition(1, 2, 3));
        kiln.Step();

        // many reads in one step: the same rows, each a list of its own (a caller that changes its list changes no other)
        var (first, second, reads) = kiln.Run(() =>
        {
            var before = PlayersTable.ListCalls;
            var a = Players.All;
            for (var i = 0; i < 20; i++) _ = Players.All;
            var b = Players.All;
            return (a, b, PlayersTable.ListCalls - before);
        });
        Assert.True(reads <= 1, $"the native list was read {reads} times for 22 reads of one snapshot");
        Assert.NotSame(first, second);
        Assert.Equal(first, second);  // every snapshot field, not just the projected fields below
        Assert.Equal(Rows(first), Rows(second));
        Assert.Equal([("Ada", 1u, AdaSteam, (WorldPosition?)new WorldPosition(1, 2, 3))], Rows(first));
        var adaJoined = first[0].JoinedStep;
        ((List<Player>)first).Clear();
        Assert.Single(kiln.Run(() => Players.All));

        // a move: the snapshot keeps the scan's position until the next step's scan
        ada.Position = new WorldPosition(4, 5, 6);
        Assert.Equal(new WorldPosition(1, 2, 3), Assert.Single(kiln.Run(() => Players.All)).Position);
        kiln.Step();
        Assert.Equal(new WorldPosition(4, 5, 6), Assert.Single(kiln.Run(() => Players.All)).Position);

        // a join: seen from the next step's scan
        kiln.Players.Join("Bob", BobSteam);
        Assert.Equal(["Ada"], kiln.Run(() => Players.All).Select(p => p.Name));
        kiln.Step();
        Assert.Equal(["Ada", "Bob"], kiln.Run(() => Players.All).Select(p => p.Name));

        // a leave, then another login into the freed slot: another join step and Steam id for the same entity
        Assert.True(ada.Leave());
        Assert.Equal(["Ada", "Bob"], kiln.Run(() => Players.All).Select(p => p.Name));
        kiln.Step();
        Assert.Equal(["Bob"], kiln.Run(() => Players.All).Select(p => p.Name));
        kiln.Players.Join("Cy", 76561198000000003);
        kiln.Step();
        var cy = Assert.Single(kiln.Run(() => Players.All), p => p.Name == "Cy");
        Assert.Equal((1u, 76561198000000003UL), (cy.Entity.Value, cy.SteamId));
        Assert.True(cy.JoinedStep > adaJoined);

        // switched off: unavailable as before; on again: the same snapshot
        kiln.Capabilities.Override("kiln.players", false);
        Assert.Throws<NotSupportedException>(() => kiln.Run(() => Players.All));
        kiln.Capabilities.ClearOverride("kiln.players");
        Assert.Equal(["Cy", "Bob"], kiln.Run(() => Players.All).Select(p => p.Name));

        // each step: one native read however many services ask
        var perStep = kiln.Run(() =>
        {
            var before = PlayersTable.ListCalls;
            for (var i = 0; i < 50; i++) _ = Players.All;
            return PlayersTable.ListCalls - before;
        });
        Assert.True(perStep <= 1, $"the native list was read {perStep} times for 50 reads of one snapshot");
    }

    [Fact]
    public void All_returns_fresh_players_and_names_on_every_call_as_the_uncached_list_did()
    {
        using var kiln = new KilnHarness();
        kiln.Boot();
        kiln.Players.Join("Ada", AdaSteam);
        kiln.Step();
        kiln.Run(() =>
        {
            var first = Assert.Single(Players.All);
            var second = Assert.Single(Players.All);
            Assert.Equal(first, second);
            Assert.NotSame(first, second);
            Assert.NotSame(first.Name, second.Name);
            var changed = first with { Name = "changed" };
            Assert.Equal("changed", changed.Name);
            Assert.Equal("Ada", Assert.Single(Players.All).Name);
        });
    }

    [Fact]
    public void The_next_harness_never_sees_the_last_ones_players()
    {
        using (var kiln = new KilnHarness())
        {
            kiln.Boot();
            kiln.Players.Join("Ada", AdaSteam);
            kiln.Step();
            Assert.Single(kiln.Run(() => Players.All));
        }
        using (var kiln = new KilnHarness())
        {
            kiln.Boot();
            kiln.Step();
            Assert.Empty(kiln.Run(() => Players.All));
            kiln.Players.Join("Bob", BobSteam);
            kiln.Step();
            Assert.Equal(["Bob"], kiln.Run(() => Players.All).Select(p => p.Name));
        }
    }

    [Fact]
    public void Server_shadow_cleanup_forgets_holders_even_when_the_loaded_table_was_already_removed()
    {
        using var kiln = new KilnHarness();
        kiln.Boot();
        kiln.Players.Join("Ada", AdaSteam);
        kiln.Step();
        kiln.Run(() =>
        {
            const BindingFlags hidden = BindingFlags.NonPublic | BindingFlags.Static;
            var holders = (System.Collections.IDictionary)typeof(Skills).GetField("InGameHolders", hidden)!.GetValue(null)!;
            try
            {
                _ = Skills.HolderOfInGame(Assert.Single(Players.All));
                Assert.True(holders.Contains(1u));
                // This is also the cleanup for a host leaving its server world. Reload can already have removed Loaded[e].
                typeof(GameShadow).GetMethod("ForgetServerSide", hidden)!.Invoke(null, null);
                Assert.Empty(holders);
            }
            finally
            {
                holders.Clear();
            }
        });
    }

    [Fact]
    public async Task All_is_independent_for_worker_readers_while_the_tick_thread_publishes_snapshots()
    {
        using var kiln = new KilnHarness();
        kiln.Boot();
        var ada = kiln.Players.Join("Ada", AdaSteam, position: new WorldPosition(0, 0, 0));
        kiln.Step();
        var readers = Enumerable.Range(0, 8).Select(_ => Task.Run(() =>
        {
            var seen = new List<Player>();
            for (var i = 0; i < 100; i++)
            {
                var p = Assert.Single(Players.All);
                Assert.Equal(("Ada", AdaSteam, 1u), (p.Name, p.SteamId, p.Entity.Value));
                Assert.True(p.Position is { } pos && pos.X == pos.Y && pos.Y == pos.Z);
                seen.Add(p);
            }
            return seen;
        })).ToArray();
        for (var i = 1; i <= 20; i++)
        {
            ada.Position = new WorldPosition(i, i, i);
            kiln.Step();
        }
        var all = (await Task.WhenAll(readers)).SelectMany(p => p).ToArray();
        Assert.Equal(800, all.Distinct(ReferenceEqualityComparer.Instance).Count());
        Assert.Equal(new WorldPosition(20, 20, 20), Assert.Single(Players.All).Position);
    }

    [Fact]
    public void A_leave_forgets_the_holder_even_with_no_registered_tree_or_active_shadow_table()
    {
        using var kiln = new KilnHarness();
        kiln.Boot();
        var ada = kiln.Players.Join("Ada", AdaSteam);
        kiln.Step();
        kiln.Run(() =>
        {
            const BindingFlags hidden = BindingFlags.NonPublic | BindingFlags.Static;
            // Production starts the service when the first tree is registered. Its callbacks outlive tree unloading.
            typeof(Skills).GetMethod("Start", hidden, Type.EmptyTypes)!.Invoke(null, null);
            _ = Skills.HolderOfInGame(Assert.Single(Players.All));
            GameShadow.Reload(ada.Entity);
        });
        ada.Leave();
        kiln.Step();
        kiln.Run(() =>
        {
            const BindingFlags hidden = BindingFlags.NonPublic | BindingFlags.Static;
            var holders = (System.Collections.IDictionary)typeof(Skills).GetField("InGameHolders", hidden)!.GetValue(null)!;
            Assert.False(holders.Contains(ada.Entity.Value));
        });
    }

    private static uint _serverSession;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int ReadClientState(uint* state)
    {
        state[1] = 1;  // game client
        state[2] = 2;  // hosting
        state[7] = _serverSession;
        return 0;
    }

    [Fact]
    public unsafe void A_new_server_world_drops_cached_holders_even_without_a_menu_tick()
    {
        using var kiln = new KilnHarness();
        kiln.Boot();
        kiln.Players.Join("Ada", AdaSteam);
        kiln.Step();
        const BindingFlags hidden = BindingFlags.NonPublic | BindingFlags.Static;
        var field = typeof(Client).GetField("_table", hidden)!;
        var saved = field.GetValue(null);
        var table = (nint*)NativeMemory.AllocZeroed((nuint)(8 * sizeof(nint)));
        table[1] = (nint)(delegate* unmanaged[Cdecl]<uint*, int>)&ReadClientState;
        try
        {
            field.SetValue(null, Pointer.Box(table, field.FieldType));
            _serverSession = 17;
            kiln.Run(() =>
            {
                var p = Assert.Single(Players.All);
                _ = Skills.HolderOfInGame(p);
                var before = Skills.HolderReads;
                _serverSession++;
                Assert.Equal(Skills.HolderOf(p.Entity), Skills.HolderOfInGame(p));
                Assert.Equal(before + 1, Skills.HolderReads);
            });
        }
        finally
        {
            field.SetValue(null, saved);
            NativeMemory.Free(table);
        }
    }

    // ---- Kiln.Skills: the holder of a player in game ----

    private static Guid _characterId;
    private static ulong _characterAccount;
    private static int _characterReads, _characterFailOnRead;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int CharactersStatus(void* status)
    {
        var s = (uint*)status;
        s[1] = 1;  // resolved
        return 0;
    }

    // kiln.characters' by_handle: Info { Size, Slot, Handle, Flags; Account; Id[16] }
    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static unsafe int CharacterByHandle(uint handle, void* info)
    {
        if (_characterFailOnRead != 0 && ++_characterReads >= _characterFailOnRead) return 2;
        if (_characterId == Guid.Empty) return 2;
        var b = (byte*)info;
        *(ulong*)(b + 16) = _characterAccount;
        _characterId.TryWriteBytes(new Span<byte>(b + 24, 16));
        return 0;
    }

    [Fact]
    public unsafe void The_holder_of_a_player_in_game_is_HolderOf_and_read_again_only_when_the_player_or_character_changed()
    {
        const BindingFlags hidden = BindingFlags.NonPublic | BindingFlags.Static;
        var tableField = typeof(PlayerCharacters).GetField("_table", hidden)!;
        var lookedField = typeof(PlayerCharacters).GetField("_looked", hidden)!;
        var savedTable = tableField.GetValue(null);
        var savedLooked = lookedField.GetValue(null);
        var table = (nint*)NativeMemory.AllocZeroed((nuint)(5 * sizeof(nint)));  // header, status, by_handle, by_slot, simulate
        table[1] = (nint)(delegate* unmanaged[Cdecl]<void*, int>)&CharactersStatus;
        table[2] = (nint)(delegate* unmanaged[Cdecl]<uint, void*, int>)&CharacterByHandle;
        _characterId = Guid.Empty;
        using var kiln = new KilnHarness();  // one harness at a time: the swapped table is put back before it ends
        kiln.Boot();
        var ada = kiln.Players.Join("Ada", AdaSteam);
        kiln.Step();
        try
        {
            tableField.SetValue(null, Pointer.Box(table, tableField.FieldType));
            lookedField.SetValue(null, true);

            // the same holder as HolderOf, read in full once
            var (holder, full, reads) = kiln.Run(() =>
            {
                var p = Assert.Single(Players.All);
                var before = Skills.HolderReads;
                var h = Skills.HolderOfInGame(p);
                for (var i = 0; i < 20; i++) Assert.Equal(h, Skills.HolderOfInGame(p));
                return (h, Skills.HolderOf(p.Entity), Skills.HolderReads - before);
            });
            Assert.Equal(full, holder);
            Assert.Equal((AdaSteam, 1u, true), (holder.SteamId, holder.Entity.Value, holder.Character.Id == Guid.Empty));
            Assert.True(reads <= 1, $"the holder was read in full {reads} times for 21 reads");

            // the character id arrives a moment after the join, then another character (as a new login would bring)
            var sameCharacter = Guid.NewGuid();
            foreach (var (id, account) in new[] { (Guid.NewGuid(), 0UL), (sameCharacter, 0UL), (sameCharacter, 4242UL), (Guid.Empty, 0UL) })
            {
                _characterId = id;
                _characterAccount = account;
                var (now, expected) = kiln.Run(() =>
                {
                    var p = Assert.Single(Players.All);
                    return (Skills.HolderOfInGame(p), Skills.HolderOf(p.Entity));
                });
                Assert.Equal(expected, now);
                Assert.Equal(id, now.Character.Id);
            }

            // A lookup disappears after the key was read, then returns to the same character. Native simulation can
            // do this from another thread (simulate clears the record handle; a later scan can restore that handle).
            _characterId = Guid.NewGuid();
            _characterAccount = 0;
            _characterReads = 0;
            _characterFailOnRead = 3;  // key's id/account succeed; HolderOf's id lookup fails
            try
            {
                var during = kiln.Run(() => Skills.HolderOfInGame(Assert.Single(Players.All)));
                Assert.True(during.Character.IsAccountOnly);
            }
            finally
            {
                _characterFailOnRead = 0;
            }
            kiln.Run(() =>
            {
                var p = Assert.Single(Players.All);
                Assert.Equal(Skills.HolderOf(p.Entity), Skills.HolderOfInGame(p));
            });

            // Ada leaves; Bob logs into her slot (same entity): Bob's holder
            Assert.True(ada.Leave());
            kiln.Step();
            kiln.Players.Join("Bob", BobSteam);
            kiln.Step();
            var (bob, bobFull) = kiln.Run(() =>
            {
                var p = Assert.Single(Players.All);
                return (Skills.HolderOfInGame(p), Skills.HolderOf(p.Entity));
            });
            Assert.Equal(bobFull, bob);
            Assert.Equal((BobSteam, 1u), (bob.SteamId, bob.Entity.Value));

            // steady: no full read at all
            var steady = kiln.Run(() =>
            {
                var p = Assert.Single(Players.All);
                var before = Skills.HolderReads;
                for (var i = 0; i < 20; i++) _ = Skills.HolderOfInGame(p);
                return Skills.HolderReads - before;
            });
            Assert.Equal(0L, steady);
        }
        finally
        {
            tableField.SetValue(null, savedTable);
            lookedField.SetValue(null, savedLooked);
            NativeMemory.Free(table);
            _characterId = Guid.Empty;
        }
    }
}
