// SPDX-License-Identifier: MIT
// Differential fixtures for the settled-cohort skip (SettledReplication). A core built with settled: false runs the
// reference loop only and is the oracle; every scenario runs on both and must leave the same trace: provider and callback
// order and views, raw frames, queue order, tokens, resolves/reseeds and delayed hosted-local posts. Skipped-pair
// assertions prove that the comparison loops, not just encoding, are avoided.
using System.Globalization;
using System.Reflection;
using System.Runtime.InteropServices;
using Kiln;
using Xunit;

namespace ReplicationTests;

[Collection("sidecars")]
public sealed class SettledSidecarTests : IDisposable
{
    private const uint A = 0x10003, B = 0x20004, Local = 0x30000;
    private static int _next;
    private readonly string _name = $"test:settled{Interlocked.Increment(ref _next)}";
    private readonly List<ReplicatedExtension<Water>> _extensions = [];
    private readonly List<IDisposable> _dispose = [];
    private Run? _active;

    public SettledSidecarTests() => Sidecars.TestCaps = ReplNetNative.CapTrack;

    public void Dispose()
    {
        foreach (var item in _dispose.AsEnumerable().Reverse()) item.Dispose();
        Sidecars.TestCaps = null;
        ExtensionAdvert.Forget(A);
        ExtensionAdvert.Forget(B);
    }

    private ReplicatedExtension<Water> Register()
    {
        var index = _extensions.Count;
        var ext = Replication.Extension<Water>($"{_name}.{index}", 1);
        _extensions.Add(ext);
        _dispose.Add(ext);
        _dispose.Add(ext.On<FakeFuel>((EntityId entity, ref Water value) =>
        {
            var r = _active!;
            r.Trace.Add($"provide:{index}:{entity.Value}:{r.View(index, entity.Value)}:{ModContext.CurrentMod?.Info.Id ?? "kiln"}");
            if (r.Faults.Contains(entity.Value)) throw new InvalidOperationException("fixture provider fault");
            var next = r.Provider is { } provide ? provide(index, entity.Value) :
                r.Absent.Contains(entity.Value) ? (Water?)null : new Water { Charges = r.Value + entity.Value, Max = (uint)index };
            if (next is not { } v) return false;
            value = v;
            return true;
        }));
        ext.Changed += change =>
        {
            var r = _active!;
            r.Trace.Add($"changed:{index}:{change.Peer?.Id ?? 0}:{change.Entity.Value}:{change.CreateTick}:" +
                $"{change.Value?.Charges.ToString(CultureInfo.InvariantCulture) ?? "absent"}:{r.View(index, change.Entity.Value)}:{ModContext.CurrentMod?.Info.Id ?? "kiln"}");
            r.Changed?.Invoke(index, change);
        };
        return ext;
    }

    private Run Execute(bool settled, Action<Run> script)
    {
        foreach (var ext in _extensions) ext.Publish(new Dictionary<uint, byte[]>());
        _active = new Run(settled, _extensions);
        script(_active);
        return _active;
    }

    private void Differential(Action<Run> script)
    {
        var release = Execute(false, script);
        var candidate = Execute(true, script);
        Assert.Equal(release.Trace.ToArray(), candidate.Trace.ToArray());
    }

    [Fact]
    public void Fully_shared_stable_peers_skip_pairs_and_keep_the_release_trace()
    {
        var ext = Register();
        Register();
        Differential(r =>
        {
            r.Absent.Add(3);
            for (uint i = 0; i < 16; i++)
                r.Remote(A + i * 128, i % 2 == 0 ? [(1u, 11u), (2u, 0u), (3u, 13u)] : [(3u, 13u), (2u, 0u), (1u, 11u)]);
            r.Tick();
            Assert.True(ext.TryView(1, out var first));
            r.Tick(); // first quiet step builds the proof after the initial join drained
            r.Tick(); // second quiet step can already use it
            Assert.Equal(r.Settled ? 90L : 0L, r.Core.LastSettledSkippedPairs); // 15 later peers * 3 entities * 2 extensions
            Assert.True(ext.TryView(1, out var idle));
            Assert.Same(first, idle);
            r.Value++;
            r.Tick();
            Assert.Equal(11u, MemoryMarshal.Read<Water>(first).Charges); // changed provider output never overwrites an older view
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            r.Tick();
            Assert.Equal(r.Settled ? 90L : 0L, r.Core.LastSettledSkippedPairs);
        });
    }

    [Fact]
    public void Faults_retain_sent_but_leave_the_view_and_successful_absence_can_settle()
    {
        var ext = Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u), (2u, 2u)]);
            r.Remote(B, [(1u, 0u), (2u, 2u)]);
            r.Tick();
            r.Tick();
            r.Faults.Add(2);
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.False(ext.TryGet(new EntityId(2), out _));
            Assert.Equal(2, r.Core.PeerStates[B].Sent.Count);
            r.Faults.Clear();
            r.Absent.Add(2);
            r.Tick();
            Assert.Single(r.Core.PeerStates[B].Sent);
            r.Tick();
            Assert.Equal(r.Settled ? 2L : 0L, r.Core.LastSettledSkippedPairs);
            r.Absent.Clear();
            r.Tick();
            Assert.True(ext.TryGet(new EntityId(2), out _));
        });
    }

    [Fact]
    public void A_partial_step_cannot_certify_an_already_advanced_peer_after_the_values_revert()
    {
        var ext = Register();
        const uint c = B + 1;
        Differential(r =>
        {
            foreach (var peer in new uint[] { A, B, c }) r.Remote(peer, [(1u, 0u), (2u, 0u)]);
            r.Settle();
            Assert.Equal(r.Settled ? 4L : 0L, r.Core.LastSettledSkippedPairs);
            r.Value++;               // A and B both flush entity 1; the fault on 2 prevents a new settled proof
            r.Faults.Add(2);
            r.Host.ThrowOnceOnResolve = c;
            Assert.Throws<InvalidOperationException>(() => r.Tick()); // before the step's samples were committed
            r.Value--;
            r.Faults.Clear();
            r.Tick();               // Release sends 1 back to its original value on BOTH advanced peers.
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.Equal(r.Value + 1, MemoryMarshal.Read<Water>(r.Core.PeerStates[B].Sent[(1, ext.Id)]).Charges);
            r.Tick();
            Assert.Equal(r.Settled ? 4L : 0L, r.Core.LastSettledSkippedPairs);
        });
    }

    [Fact]
    public void A_resync_inside_the_peers_own_changed_callback_cannot_be_certified_after_flush()
    {
        var ext = Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u)]);
            r.Remote(B, [(1u, 0u)]);
            r.Settle();
            var resynced = false;
            r.Changed = (_, change) =>
            {
                if (change.Peer?.Id == B && !resynced)
                    resynced = r.Core.OnResync(B, [new SidecarWire.ResyncItem(1, 0)], r.Now);
            };
            r.Value++;
            r.Tick();
            Assert.True(resynced);
            Assert.Empty(r.Core.PeerStates[B].Sent);
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.Contains((1u, ext.Id), r.Core.PeerStates[B].Sent.Keys);
        });
    }

    [Fact]
    public void Sparse_extensions_and_entities_sample_after_earlier_peers_reentrant_callbacks()
    {
        Register();
        var later = Register();
        Differential(r =>
        {
            var laterValue = 5u;
            r.Provider = (index, entity) => new Water { Charges = index == 1 || entity == 2 ? laterValue : r.Value };
            r.Remote(A, [(1u, 0u)], extensions: [_extensions[0]]);
            r.Remote(B, [(1u, 0u), (2u, 0u)]);
            r.Tick();
            r.Tick();
            var resynced = false;
            r.Changed = (index, change) =>
            {
                if (index != 0 || change.Peer?.Id != A) return;
                laterValue = 99;
                r.Trace.Add("mutated-before-B-first-encounter");
                resynced = r.Core.OnResync(B, [new SidecarWire.ResyncItem(1, 0)], r.Now);
                r.Core.OnEvents([Ev(B, ReplNetNative.TrackCreated, 2, 0)]);
            };
            r.Value++;
            r.Tick();
            Assert.True(resynced);  // Changed catches handler exceptions; assert outside the callback
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.True(later.TryGet(new EntityId(1), out var v));
            Assert.Equal(99u, v.Charges); // a global presample would have captured 5 before A's callback
            Assert.True(later.TryGet(new EntityId(2), out v));
            Assert.Equal(99u, v.Charges);
        });
    }

    [Fact]
    public void An_indexed_step_continues_at_B_after_A_changes_Bs_interest_and_invalidates_providers()
    {
        var ext = Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u)]);
            r.Remote(B, [(1u, 0u)]);
            r.Settle();
            Assert.Equal(r.Settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
            var laterValue = 5u;
            r.Provider = (_, entity) => new Water { Charges = entity == 2 ? laterValue : r.Value + entity };
            r.Changed = (_, change) =>
            {
                if (change.Peer?.Id != A) return;
                laterValue = 99;
                r.Entities.Add(2);
                r.Host.WithFuel.Add(2);
                r.Core.OnEvents([Ev(B, ReplNetNative.TrackCreated, 2, 12)]);
                r.Core.ProvidersChanged(); // the current step must retain its samples, not replay A's provider
            };
            r.Value++;
            var start = r.Trace.Count;
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.Equal(2, r.Trace.Skip(start).Count(line => line.StartsWith("provide:", StringComparison.Ordinal)));
            Assert.True(ext.TryGet(new EntityId(2), out var value));
            Assert.Equal(99u, value.Charges); // first sampled on B, after A's callback
            Assert.Equal(99u, MemoryMarshal.Read<Water>(r.Core.PeerStates[B].Sent[(2, ext.Id)]).Charges);
            r.Tick(); // the next step must also recover without stale proofs
        });
    }

    [Fact]
    public void Refused_data_spends_tokens_and_advances_sent_but_refused_defs_does_not()
    {
        Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u), (2u, 2u)]);
            r.Host.Maps[Local] = [(1u, 0u), (2u, 2u)];
            r.Core.Seen(Local, 0, ReplNative.PeerLocal);
            r.Entities.UnionWith([1, 2]);
            r.Remote(B, [(1u, 0u), (2u, 2u)]);
            r.Core.Budget = 18; // exactly one Water UPDATE item
            r.Host.Refuse = (peer, msg) => peer == B && msg == SidecarWire.Defs || msg == SidecarWire.Update;
            r.Tick();
            var a = r.Core.PeerStates[A];
            Assert.Equal(0d, a.Tokens);
            Assert.Single(a.Sent);
            Assert.Single(a.Queue);
            Assert.Equal(-1, r.Core.PeerStates[B].DefsVersion);
            Assert.Empty(r.Core.PeerStates[B].Sent);
            Assert.Single(r.Host.Posts);
            r.Host.Refuse = (_, msg) => msg == SidecarWire.Update;
            r.Core.Budget = 1024;
            r.Tick();
            Assert.Equal(2, a.Sent.Count);
            Assert.Empty(a.Queue);
            Assert.Equal(2, r.Core.PeerStates[B].Sent.Count);
            r.Host.DrainPosts(); // client callbacks see the newly published view, not a replayed provider invocation
            r.Settle();
            Assert.Empty(r.Host.Posts);
            Assert.Equal(r.Settled ? 2L : 0L, r.Core.LastSettledSkippedPairs);
        });
    }

    [Fact]
    public void Tracking_resync_reseed_capability_and_reconnect_invalidate_the_certificate()
    {
        Register();
        Differential(r =>
        {
            // createTick 0 for both: a gap sets a peer's ticks to 0, and its pairs share another peer's certificate only with
            // the same tracked ticks (so the gap below leaves B sharing A's)
            r.Remote(A, [(1u, 0u), (2u, 0u)]);
            r.Remote(B, [(1u, 0u), (2u, 0u)]);
            r.Settle();
            void Invalidated()
            {
                r.Tick();
                Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
                r.Settle();
                Assert.Equal(r.Settled ? 2L : 0L, r.Core.LastSettledSkippedPairs);
            }
            r.Core.OnEvents([Ev(B, ReplNetNative.TrackCreated, 1, 0)]); // same/zero tick is still a new proof generation
            Invalidated();
            r.Core.OnEvents([Ev(B, ReplNetNative.TrackDestroyed, 1, 0), Ev(B, ReplNetNative.TrackCreated, 1, 0)]);
            Invalidated();
            Assert.True(r.Core.OnResync(B, [new SidecarWire.ResyncItem(1, 0)], r.Now));
            Invalidated();
            var map = r.Host.Maps[B];
            r.Host.Maps.Remove(B); // an unreadable GAP cannot certify anything
            r.Core.OnEvents([Ev(B, ReplNetNative.TrackGap, 0, 0)]);
            r.Tick();
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            r.Host.Maps[B] = map;
            Invalidated();
            var channels = Channels(r.Host.Net[B]);
            channels.Clear();
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            channels[SidecarWire.Channel] = 7;
            Invalidated();
            ExtensionAdvert.Announce(B, "");
            r.Tick();
            Assert.Empty(r.Core.PeerStates[B].Sent);
            ExtensionAdvert.Forget(B);
            Invalidated();
            r.Host.Net[B] = Peer(B, r.Advert(_extensions));
            r.Tick(); // same id and capabilities, distinct connection: the reference keeps Sent too, so nothing to compare
            Assert.Equal(r.Settled ? 2L : 0L, r.Core.LastSettledSkippedPairs);
            r.Core.OnEvents([Ev(B, ReplNetNative.TrackPeerGone, 0, 0)]);
            r.Core.Seen(B, 4, 0);
            Invalidated();
        });
    }

    [Fact]
    public void A_gap_sends_every_value_of_that_peer_again_under_createTick_0_in_both_loops()
    {
        Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 10u), (2u, 20u)]);
            r.Remote(B, [(1u, 10u), (2u, 20u)]);
            r.Settle();
            Assert.Equal(r.Settled ? 2L : 0L, r.Core.LastSettledSkippedPairs);  // B's pairs share A's
            var a = r.Core.PeerStates[A];
            var b = r.Core.PeerStates[B];
            var (framesA, framesB) = (a.FramesSent, b.FramesSent);
            var mark = r.Trace.Count;
            r.Host.Maps[A] = [(1u, 10u), (2u, 25u)];  // 2 was destroyed and created again inside A's gap; the provider's bytes are the same
            r.Core.OnEvents([Ev(A, ReplNetNative.TrackGap, 0, 0)]);
            r.Tick();
            Assert.Equal(framesA + 1, a.FramesSent);  // one UPDATE message: both values, no generation trusted
            Assert.Equal(framesB, b.FramesSent);
            Assert.Equal((0u, 0u), (a.Tracked[1], a.Tracked[2]));
            Assert.Equal((10u, 20u), (b.Tracked[1], b.Tracked[2]));
            var changed = r.Trace.Skip(mark).Where(t => t.StartsWith("changed:", StringComparison.Ordinal)).ToList();
            Assert.Equal([$"changed:0:{A}:1:0:", $"changed:0:{A}:2:0:"], changed.Select(t => string.Join(':', t.Split(':').Take(5)) + ":").ToList());
            r.Settle();
            Assert.Equal(framesA + 1, a.FramesSent);  // and once only
            Assert.Equal(framesB, b.FramesSent);
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);  // A's ticks are 0 now, B's are not: they no longer share a certificate
            // both entities are destroyed and created again in view of both: the creates name A's generations again, and A
            // shares B's certificate again (no reconnect needed)
            r.Core.OnEvents([Ev(A, ReplNetNative.TrackDestroyed, 1, 40), Ev(A, ReplNetNative.TrackCreated, 1, 41),
                Ev(A, ReplNetNative.TrackDestroyed, 2, 40), Ev(A, ReplNetNative.TrackCreated, 2, 42),
                Ev(B, ReplNetNative.TrackDestroyed, 1, 40), Ev(B, ReplNetNative.TrackCreated, 1, 41),
                Ev(B, ReplNetNative.TrackDestroyed, 2, 40), Ev(B, ReplNetNative.TrackCreated, 2, 42)]);
            r.Tick();
            Assert.Equal((41u, 42u), (a.Tracked[1], a.Tracked[2]));
            r.Settle();
            Assert.Equal(r.Settled ? 2L : 0L, r.Core.LastSettledSkippedPairs);
        });
    }

    [Fact]
    public void A_destroy_and_create_in_one_batch_or_a_gap_that_hides_the_create_send_the_new_generation_in_both_loops()
    {
        Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 10u), (2u, 20u)]);
            r.Remote(B, [(1u, 10u), (2u, 20u)]);
            r.Settle();
            Assert.Equal(r.Settled ? 2L : 0L, r.Core.LastSettledSkippedPairs);
            var a = r.Core.PeerStates[A];
            var b = r.Core.PeerStates[B];
            var (framesA, framesB) = (a.FramesSent, b.FramesSent);
            var mark = r.Trace.Count;
            // A: 2 destroyed and created again in one batch. B: 2's destroy came, its create was in the records a gap dropped
            // (the map has it under createTick 0). The CLEARs have not gone out; the provider's bytes are the same.
            r.Host.Maps[B] = [(1u, 10u), (2u, 0u)];
            r.Core.OnEvents([Ev(A, ReplNetNative.TrackDestroyed, 2, 30), Ev(A, ReplNetNative.TrackCreated, 2, 31),
                Ev(B, ReplNetNative.TrackDestroyed, 2, 30), Ev(B, ReplNetNative.TrackGap, 0, 0)]);
            r.Tick();
            Assert.Equal((framesA + 1, framesB + 1), (a.FramesSent, b.FramesSent));  // one UPDATE message each, no CLEAR
            var changed = r.Trace.Skip(mark).Where(t => t.StartsWith("changed:", StringComparison.Ordinal))
                .Select(t => string.Join(':', t.Split(':').Take(5)) + ":").ToList();
            // A: only 2 went again, under its new tick. B's gap: all of its values, under 0.
            string[] expected = [$"changed:0:{A}:2:31:", $"changed:0:{B}:1:0:", $"changed:0:{B}:2:0:"];
            Assert.Equal(expected.OrderBy(t => t, StringComparer.Ordinal).ToList(), changed.OrderBy(t => t, StringComparer.Ordinal).ToList());
            r.Settle();
            Assert.Equal((framesA + 1, framesB + 1), (a.FramesSent, b.FramesSent));  // and once only
        });
    }

    [Fact]
    public void Provider_changes_and_the_safety_pass_invalidate_without_changing_first_encounters()
    {
        var ext = Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u)]);
            r.Remote(B, [(1u, 0u)]);
            r.Tick();
            r.Tick();
            using (ext.On<FakeFuel>((EntityId _, ref Water value) => { value = new Water { Charges = 123 }; return true; }))
            {
                // This isolated core is not told about the new provider (only the live server's core is). The first
                // provider still wins, so no value changes: skipping stays exactly the reference behaviour.
                r.Tick();
                Assert.Equal(r.Settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
                r.Tick();
                Assert.Equal(r.Settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
            }
            r.Tick();
            Assert.Equal(r.Settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
            r.Tick();
            r.Core.ProvidersChanged();
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            r.Host.WithFuel.Clear();
            r.Now = 5.1;
            r.Tick(); // samples from the old component match, THEN the five-second safety pass invalidates it
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.False(ext.TryGet(new EntityId(1), out _));
        });
    }

    [Fact]
    public void Proof_invalidation_does_not_change_when_the_reference_core_rematches_components()
    {
        var ext = Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u)]);
            r.Remote(B, [(1u, 0u)]);
            r.Host.WithFuel.Clear();
            r.Tick(); // the first reseeds: B's makes the component test of 1 (a create it did not see) again
            r.Tick(); // record a negative match on the reference path
            r.Host.WithFuel.Add(1);
            using var another = ext.On<FakeFuel>((EntityId _, ref Water value) => true);
            r.Tick(); // the isolated core did not receive the live server's ProvidersChanged notification
            Assert.False(ext.TryGet(new EntityId(1), out _));
            r.Core.ProvidersChanged();
            r.Tick();
            Assert.True(ext.TryGet(new EntityId(1), out _));
        });
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Registration_reseeds_defs_and_a_new_table_cannot_use_old_proofs(bool settled)
    {
        var ext = Register();
        Execute(settled, r =>
        {
            r.Remote(A, [(1u, 0u)]);
            r.Remote(B, [(1u, 0u)]);
            r.Tick();
            r.Tick();
            using (Replication.Extension<Water>(_name + ".temporary", 1))
            {
                r.Tick();
                Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
                Assert.All(r.Core.PeerStates.Values, p => Assert.Equal(Sidecars.Version, p.DefsVersion));
                Assert.True(ext.TryGet(new EntityId(1), out _));
            }
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            r.Settle();
            Assert.Equal(settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
        });
    }

    [Fact]
    public void Proof_peer_limit_falls_back_and_does_not_limit_delivery()
    {
        Register();
        Execute(true, r =>
        {
            for (uint i = 0; i < SettledReplication.MaxPeers + 1; i++) r.Remote(A + i * 128, [(1u, 0u)]);
            r.Settle();
            Assert.Equal(0, r.Core.SettledAdmissions);
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.All(r.Core.PeerStates.Values, p => Assert.Single(p.Sent));
        });
    }

    [Fact]
    public void Single_and_disjoint_peers_never_build_the_sample_index_but_shared_interest_can_reenter()
    {
        Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u)]);
            r.Settle();
            Assert.Equal((0, 0), (r.Core.SettledAdmissions, r.Core.SettledRetainedPairs));
            r.Remote(B, [(2u, 0u)]);
            r.Settle();
            Assert.Equal((0, 0), (r.Core.SettledAdmissions, r.Core.SettledRetainedPairs));
            r.Core.OnEvents([Ev(B, ReplNetNative.TrackDestroyed, 2, 0), Ev(B, ReplNetNative.TrackCreated, 1, 0)]);
            r.Settle();
            Assert.Equal(r.Settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
        });
    }

    [Fact]
    public void Sustained_churn_drops_the_index_without_reprobes_then_quiet_peers_reenter()
    {
        Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u)]);
            r.Remote(B, [(1u, 0u)]);
            r.Settle();
            var starts = r.Core.SettledAdmissions;
            Assert.Equal(r.Settled ? 1 : 0, starts);
            for (var i = 0; i < 35; i++) { r.Value++; r.Tick(); }
            Assert.Equal((starts, 0), (r.Core.SettledAdmissions, r.Core.SettledRetainedPairs));
            r.Settle();
            Assert.Equal(r.Settled ? 2 : 0, r.Core.SettledAdmissions);
            Assert.Equal(r.Settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
        });
    }

    [Fact]
    public void Equal_provider_output_shares_one_payload_between_sent_and_view_and_revisions_follow_the_outcome()
    {
        var ext = Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u)]);
            r.Remote(B, [(1u, 0u)]);
            r.Settle();
            Assert.True(ext.TryView(1, out var shown));
            if (r.Settled)
            {
                // a fresh provider array with equal bytes is replaced by the instance Sent and the view already hold
                Assert.Same(shown, r.Core.PeerStates[A].Sent[(1, ext.Id)]);
                Assert.Same(shown, r.Core.PeerStates[B].Sent[(1, ext.Id)]);
            }
            r.Faults.Add(1);
            r.Tick();               // a fault is never a settled baseline
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            r.Faults.Clear();
            r.Tick();               // same bytes as before the fault: a new revision all the same, and B is compared
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            r.Tick();
            Assert.Equal(r.Settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
            r.Absent.Add(1);
            r.Tick();               // absence is an outcome of its own: CLEAR to both
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.Empty(r.Core.PeerStates[B].Sent);
            r.Tick();
            Assert.Equal(r.Settled ? 1L : 0L, r.Core.LastSettledSkippedPairs);
        });
    }

    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Sample_budget_exhaustion_falls_back_to_the_step_memo_pauses_and_recovers(bool byteLimit)
    {
        Register();
        Register();
        Differential(r =>
        {
            r.Host.Maps[Local] = [(3u, 0u)];  // the hosted client samples first: two pairs outside the cohort
            r.Core.Seen(Local, 0, ReplNative.PeerLocal);
            r.Entities.Add(3);
            r.Host.WithFuel.Add(3);
            r.Remote(A, [(1u, 0u), (2u, 0u)]);
            r.Remote(B, [(1u, 0u), (2u, 0u)]);
            r.Settle();
            r.Host.DrainPosts();
            Assert.Equal(r.Settled ? 4L : 0L, r.Core.LastSettledSkippedPairs);
            if (r.Core.Settled is { } index)
            {
                // the cohort alone fits; with the local client's samples the budget runs out inside A's comparison.
                // A's remaining pairs, B and the Publish then read every sample, indexed or not, from the step's memo.
                if (byteLimit) index.ByteLimit = 5 * Marshal.SizeOf<Water>();
                else index.PairLimit = 4;
            }
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.Equal(0, r.Core.SettledRetainedPairs); // exhaustion drops the tables and certificates
            r.Tick();
            Assert.Equal(0L, r.Core.LastSettledSkippedPairs);
            Assert.Equal(0, r.Core.SettledRetainedPairs); // paused: the reference loop, nothing retained
            if (r.Core.Settled is { } restored)
            {
                restored.ByteLimit = SettledReplication.MaxBytes;
                restored.PairLimit = SettledReplication.MaxPairs;
            }
            r.Resume();
            Assert.Equal(r.Settled ? 4L : 0L, r.Core.LastSettledSkippedPairs);
            r.Host.DrainPosts();
        });
    }

    [Fact]
    public void Repeated_proof_failures_pause_admission_and_the_pause_grows()
    {
        Register();
        Differential(r =>
        {
            r.Remote(A, [(1u, 0u), (2u, 0u)]);
            r.Remote(B, [(1u, 0u), (2u, 0u)]);
            r.Settle();
            var admissions = r.Core.SettledAdmissions;
            Assert.Equal(r.Settled ? 1 : 0, admissions);
            r.Faults.Add(2);        // a provider that keeps throwing: no step can certify anything
            r.Tick();
            r.Tick();               // the second failed proof closes the index
            for (var i = 0; i < SettledReplication.FirstPause; i++)
            {
                r.Tick();
                Assert.Equal(0, r.Core.SettledRetainedPairs);
            }
            r.Tick();               // probes again once, fails twice more, and waits twice as long
            Assert.Equal(r.Settled ? admissions + 1 : 0, r.Core.SettledAdmissions);
            r.Tick();
            for (var i = 0; i < 2 * SettledReplication.FirstPause; i++)
            {
                r.Tick();
                Assert.Equal(0, r.Core.SettledRetainedPairs);
            }
            r.Faults.Clear();
            r.Resume(0);
            Assert.Equal(r.Settled ? 2L : 0L, r.Core.LastSettledSkippedPairs);
            Assert.Equal(r.Settled ? admissions + 2 : 0, r.Core.SettledAdmissions);
        });
    }

    [Fact]
    public void The_switch_is_fixed_per_core_and_only_KILN_REPL_SETTLED_0_turns_the_default_off()
    {
        var env = Environment.GetEnvironmentVariable("KILN_REPL_SETTLED")?.Trim();
        var off = env is not null && (env == "0" || env.Equals("false", StringComparison.OrdinalIgnoreCase) || env.Equals("off", StringComparison.OrdinalIgnoreCase));
        Assert.Equal(!off, SidecarServerCore.SettledDefault);
        var host = new Host([]);
        Assert.Equal(SidecarServerCore.SettledDefault, new SidecarServerCore(host).Settled is not null);
        Assert.Null(new SidecarServerCore(host, settled: false).Settled);
        Assert.NotNull(new SidecarServerCore(host, settled: true).Settled);
    }

    [Fact]
    public void Kill_switch_parsing_accepts_operator_spellings_without_disabling_other_values()
    {
        var off = typeof(SidecarServerCore).GetMethod("Off", BindingFlags.Static | BindingFlags.NonPublic)!
            .CreateDelegate<Func<string?, bool>>();
        foreach (var value in new string?[] { null, "", "1", "true", "on", "no", "00" }) Assert.False(off(value));
        foreach (var value in new[] { "0", " 0 ", "false", "FaLsE", " off ", "OFF" }) Assert.True(off(value));
    }

    private static ReplNetNative.TrackEvent Ev(uint peer, byte kind, uint entity, uint tick) =>
        new() { Peer = peer, Kind = kind, Entity = entity, Tick = tick, Machine = 4 };

    private static Dictionary<string, ushort> Channels(NetPeer peer) =>
        (Dictionary<string, ushort>)typeof(NetPeer).GetField("Channels", BindingFlags.NonPublic | BindingFlags.Instance)!.GetValue(peer)!;

    private static NetPeer Peer(uint id, string advert)
    {
        var p = (NetPeer)Activator.CreateInstance(typeof(NetPeer), BindingFlags.NonPublic | BindingFlags.Instance, null, [id], null)!;
        typeof(NetPeer).GetProperty(nameof(NetPeer.State))!.SetValue(p, NetPeerState.Ready);
        typeof(NetPeer).GetProperty(nameof(NetPeer.Properties))!.SetValue(p, new Dictionary<string, string> { ["repl.ext"] = advert });
        Channels(p)[SidecarWire.Channel] = 7;
        return p;
    }

    private sealed class Run
    {
        internal readonly bool Settled;
        internal readonly Host Host;
        internal readonly SidecarServerCore Core;
        internal readonly List<string> Trace = [];
        internal readonly HashSet<uint> Entities = [], Absent = [], Faults = [];
        private readonly IReadOnlyList<ReplicatedExtension<Water>> _extensions;
        internal Func<int, uint, Water?>? Provider;
        internal Action<int, ReplExtensionChanged<Water>>? Changed;
        internal uint Value = 10;
        internal double Now;
        private uint _tick;

        internal Run(bool settled, IReadOnlyList<ReplicatedExtension<Water>> extensions)
        {
            Settled = settled;
            _extensions = extensions;
            Host = new Host(Trace);
            Core = new SidecarServerCore(Host, settled) { Budget = 1024 * 1024 };
        }

        internal string Advert(IEnumerable<ReplicatedExtension> extensions) => ExtensionAdvert.Join(extensions);

        internal void Remote(uint id, (uint Entity, uint Ct)[] map, ReplicatedExtension[]? extensions = null)
        {
            Host.Net[id] = Peer(id, Advert(extensions ?? _extensions.Cast<ReplicatedExtension>().ToArray()));
            Host.Maps[id] = map;
            Entities.UnionWith(map.Select(e => e.Entity));
            Host.WithFuel.UnionWith(Entities);
            Core.Seen(id, 4, 0);
        }

        internal string View(int index, uint entity) => _extensions[index].TryGet(new EntityId(entity), out var value) ?
            $"{value.Charges}/{value.Max}" : "absent";

        // Allow discovery/seed, a quiet reference tick, the first indexed sample and the first proven skip.
        internal void Settle() { for (var i = 0; i < 4; i++) Tick(); }

        // Past a pause after two failed proofs (and its first indexed step).
        internal void Resume(int pause = SettledReplication.FirstPause) { for (var i = 0; i < pause + 2; i++) Tick(); }

        internal void Tick()
        {
            Trace.Add($"step:{++_tick}");
            Core.Step(Now, _tick);
            foreach (var p in Core.PeerStates.Values)
            {
                Trace.Add($"peer:{p.Id}:{p.Tokens.ToString("R", CultureInfo.InvariantCulture)}:{p.Refilled.ToString("R", CultureInfo.InvariantCulture)}:{p.DefsVersion}:{p.FramesSent}:{p.Reseed}");
                foreach (var (key, bytes) in p.Sent) Trace.Add($"sent:{p.Id}:{key}:{Convert.ToHexString(bytes)}");
                foreach (var (key, q) in p.Queue) Trace.Add($"queued:{p.Id}:{key}:{q.CreateTick}:{q.Order}:{(q.Value is null ? "clear" : Convert.ToHexString(q.Value))}");
            }
            for (var i = 0; i < _extensions.Count; i++)
                foreach (var e in Entities.Order()) Trace.Add($"view:{i}:{e}:{View(i, e)}");
            Now += 0.1;
        }
    }

    private sealed class Host(List<string> trace) : ISidecarHost
    {
        internal readonly HashSet<uint> WithFuel = [];
        internal readonly Dictionary<uint, (uint, uint)[]> Maps = new();
        internal readonly Dictionary<uint, NetPeer> Net = new();
        internal readonly Queue<Action> Posts = new();
        internal Func<uint, ushort, bool>? Refuse;
        internal uint? ThrowOnceOnResolve;
        public bool Has(uint entity, string component) => component == FakeFuel.Name && WithFuel.Contains(entity);
        public (uint Entity, uint CreateTick)[]? PeerEntities(uint peer)
        {
            trace.Add($"map:{peer}");
            return Maps.GetValueOrDefault(peer);
        }
        public IReadOnlyCollection<uint>? Find(string component)
        {
            trace.Add($"find:{component}");
            return WithFuel;
        }
        public bool Send(SidecarPeer peer, ushort message, byte[] body)
        {
            var accepted = Refuse?.Invoke(peer.Id, message) != true;
            trace.Add($"frame:{peer.Id}:{message}:{accepted}:{Convert.ToHexString(body)}");
            return accepted;
        }
        public PeerFacts Resolve(uint peer, byte flags)
        {
            trace.Add($"resolve:{peer}");
            if (ThrowOnceOnResolve == peer)
            {
                ThrowOnceOnResolve = null;
                throw new InvalidOperationException("fixture interrupted the step");
            }
            return PeerFacts.Of(peer, flags, Net);
        }
        public void PostToClient(Action work)
        {
            trace.Add("post");
            Posts.Enqueue(work);
        }
        internal void DrainPosts()
        {
            while (Posts.TryDequeue(out var work)) { trace.Add("client-run"); work(); }
        }
        public int MaxMessageBytes => 60 * 1024;
        public void Log(LogLevel level, string line) => trace.Add($"log:{level}:{line}");
    }
}
