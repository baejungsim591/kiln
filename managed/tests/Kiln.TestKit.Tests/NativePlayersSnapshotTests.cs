// SPDX-License-Identifier: MIT
// kiln.players publishes every row field under Scans, not just joins/leaves. Session end clears counts without a scan.
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Xunit;

namespace Kiln.TestKit.Tests;

public sealed unsafe class NativePlayersSnapshotTests
{
    private static PlayersAbi.Player _row;
    private static ulong _scan;
    private static uint _count, _source;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int Status(PlayersAbi.Status* s)
    {
        *s = new PlayersAbi.Status
        {
            Size = (uint)sizeof(PlayersAbi.Status), Source = _source, Records = 1,
            Slots = 16, InGame = _count, Connected = _count, Scans = _scan,
        };
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int List(uint flags, PlayersAbi.Player* rows, uint capacity, uint* count)
    {
        *count = _count;
        if (_source == 0) return FakeTables.Unavailable;
        if (_count != 0 && capacity != 0) *rows = _row;
        return 0;
    }

    [Fact]
    public void All_refreshes_every_row_field_without_a_roster_event_and_clears_at_session_end_without_a_scan()
    {
        using var kiln = new KilnHarness();
        kiln.Boot();
        var table = (PlayersAbi.Table*)PlayersTable.Create();
        var status = table->Status;
        var list = table->List;
        try
        {
            _source = 1;
            _count = 1;
            _scan = 1000000;
            _row = new PlayersAbi.Player { Entity = 3, Slot = 2, State = PlayersAbi.StateInGame };
            table->Status = &Status;
            table->List = &List;
            var first = Assert.Single(Players.All);
            Assert.False(first.IsAdminKnown);
            Assert.False(first.IsInGameplayKnown);
            Assert.Null(first.Position);

            _row.Flags = 0xff;
            _row.Permissions = (uint)PlayerPermissions.KickBan;
            _row.UserGroup = 17;
            _row.Handle = 130;
            _row.IsAdmin = 1;
            _row.AccountId = 42;
            _row.SteamId = 76561198000000003;
            _row.X = 4; _row.Y = 5; _row.Z = 6;
            _row.JoinedStep = 23;
            _row.NameLen = 3;
            fixed (byte* name = _row.Name) { name[0] = (byte)'Z'; name[1] = (byte)'e'; name[2] = (byte)'d'; }
            ++_scan;  // no LastSeq change, and the roster's counts, world, table and entity remain identical
            var expected = new Player
            {
                Entity = new(3), Slot = 2, State = PlayerState.InGame, Name = "Zed", SteamId = _row.SteamId,
                Handle = 130, AccountId = 42, JoinedStep = 23, IsAdmin = true, IsAdminKnown = true,
                Permissions = PlayerPermissions.KickBan, PermissionsKnown = true, UserGroupId = 17,
                Position = new WorldPosition(4, 5, 6), IsInGameplay = true, IsInGameplayKnown = true,
            };
            Assert.Equal(expected, Assert.Single(Players.All));
            Assert.Equal(expected, Assert.Single(Players.All));
            Assert.False(first.IsAdminKnown);  // a retained result stays a snapshot

            _count = 0;  // native end_session clears the roster without advancing Scans
            Assert.Empty(Players.All);
            _source = 0;
            Assert.Throws<NotSupportedException>(() => Players.All);
            _source = 1;
            Assert.Empty(Players.All);
        }
        finally
        {
            table->Status = status;
            table->List = list;
        }
    }
}
