// SPDX-License-Identifier: MIT
// Settled-cohort skip for SidecarServerCore (tick thread, one instance per core; KILN_REPL_SETTLED=0 turns it off).
// When every remote peer with extensions tracks the same entities and nothing changed since each of them last drained
// its queue, the reference loop for a later peer would only compare equal bytes and remove absent queue keys: no frame,
// no Changed, no queue order. Such a peer's two comparison loops are skipped; everything around them (facts, reseed,
// capabilities, DEFS, token refill, local delivery, Publish, the safety pass) runs exactly as without the skip.
//
// Why a skip is safe. A peer is "settled" at revision R after a step in which it compared every pair it tracks, none of
// those samples faulted, and its queue was empty after Flush: its Sent then holds every sampled value (refused DATA
// advances Sent as well) and lacks every absent one. Each sample carries a revision that changes whenever its outcome
// (fault, absence or bytes) differs from the previous step, so the largest revision over a fixed set of pairs grows as
// soon as any of them changes and never returns to R. Any step the index does not observe (not admitted, interrupted by
// an exception, over budget, invalidated) drops every table and proof. The peer's SettledGeneration changes on all else
// that can touch Tracked, Has, Sent or Queue outside the loop (track events, RESYNC, reseed, extension gain/loss, DEFS).
// So: same generation, an empty queue, the same tracked entities and extensions as the step's source peer, and the
// source's unchanged, fault-free samples at the same largest revision R prove that the loop would change nothing.
// Samples are taken in release order by whoever meets a pair first; a peer that is not skipped is compared at its normal
// place in the step with the step's memo, so no provider runs twice and callbacks between peers see release state.
//
// Cost when it does not apply. Admission is O(peers) per step (the exact interest comparison is re-walked only after a
// peer's generation moved) and needs two or more remote peers with the same interest, drained queues and no two busy
// steps in a row. Two admitted steps in a row in which the proof failed close the index and drop its tables until a
// pause (16 steps, doubling to 1,024) has passed. Without admission the step runs the reference loop and Value as they
// are, with no table, lookup or allocation of this class.
namespace Kiln;

internal sealed class SettledReplication
{
    // Bounds of the retained tables: samples of one step (the previous step's are kept too) and their payload bytes.
    internal const int MaxPairs = 16 * 1024, MaxBytes = 4 * 1024 * 1024, MaxPeers = 64;
    internal const int FirstPause = 16, LastPause = 1024;

    /// <summary>One pair's outcome this step. Ok false: the provider threw (never a settled baseline).</summary>
    internal readonly record struct Sampled(byte[]? Value, long Revision, bool Ok, bool Unchanged);

    /// <summary>One extension's samples. Values becomes the extension's published view when it changed.</summary>
    internal sealed class Lane
    {
        internal Dictionary<uint, Sampled> Previous = new(), Current = new();
        internal Dictionary<uint, byte[]> Values = new();
        internal Dictionary<uint, byte[]>? Shown;  // the view published before this step
        internal bool Changed, Published;
        internal long Step = -1;
    }

    /// <summary>What a peer's comparison saw: pair count, the largest revision, any fault or changed sample.</summary>
    internal struct Scan
    {
        internal int Count;
        internal long Revision;
        internal bool Faulted, Changed;

        [System.Runtime.CompilerServices.MethodImpl(System.Runtime.CompilerServices.MethodImplOptions.AggressiveInlining)]
        internal void Add(in Sampled s)
        {
            Count++;
            if (s.Revision > Revision) Revision = s.Revision;
            Faulted |= !s.Ok;
            Changed |= !s.Unchanged;
        }
    }

    private sealed class Proof(SidecarPeer peer)
    {
        internal readonly SidecarPeer Peer = peer;
        internal long Generation = -1, Revision = -1;           // settled at
        internal SidecarPeer? Source;                            // same interest as this source (cached by generations)
        internal long SourceGeneration = -1, MemberGeneration = -1;
        internal bool Same;
    }

    private readonly record struct Source(SidecarPeer Peer, long Generation, Scan Scan);

    private readonly Dictionary<ushort, Lane> _lanes = new();
    private Dictionary<ushort, Dictionary<uint, byte[]>> _views = new();  // the core's published views
    private readonly Dictionary<uint, Proof> _proofs = new();
    private long _revision, _step, _orderAtStart, _shape = long.MinValue;
    private int _version = -1, _pairs, _bytes, _busy, _failures, _pause, _pauseNext = FirstPause;
    private bool _open, _indexed, _warm, _overflow, _invalid, _shared;
    private Source? _source;

    // Limits of one step's samples; tests lower them to exercise exhaustion.
    internal int PairLimit = MaxPairs, ByteLimit = MaxBytes;

    /// <summary>Pairs whose comparison was skipped in the last step.</summary>
    internal long SkippedPairs { get; private set; }

    /// <summary>How often the index was built (first admission and every re-admission after it was dropped).</summary>
    internal int Admissions { get; private set; }

    /// <summary>Samples kept for the next step's comparison.</summary>
    internal int RetainedPairs
    {
        get
        {
            var n = 0;
            foreach (var lane in _lanes.Values) n += lane.Previous.Count + lane.Current.Count;
            return n;
        }
    }

    // ------------------------------------------------------------------------------------------------ admission ----

    /// <summary>Start of a step. True: this step samples through the index. False: the reference loop runs and nothing
    /// is retained (a step the index does not observe can change Sent without changing a revision).</summary>
    internal bool Begin(Dictionary<uint, SidecarPeer> peers, Dictionary<ushort, Dictionary<uint, byte[]>> views, int version, long order)
    {
        _views = views;
        // A step that threw left some peers half advanced: nothing the index holds can certify them.
        if (_open || version != _version || _invalid) Drop();
        _open = true;
        _version = version;
        _orderAtStart = order;
        _step++;
        SkippedPairs = 0;
        _source = null;
        _pairs = _bytes = 0;
        _overflow = false;
        _indexed = false;
        // Two consecutive steps that queued new work (a join, value churn) are not worth sampling: wait for a quiet one.
        if (_pause > 0) _pause--;
        else if (_busy < 2 && Shared(peers, version)) _indexed = true;
        if (!_indexed) Drop();
        else if (!_warm) Admissions++;
        return _indexed;
    }

    /// <summary>The admission filter, O(peers): at least two remote peers with extensions, all drained, current DEFS, the
    /// same counts, and (re-walked only after some peer's generation moved) the same tracked entities and extensions.
    /// A hint only: every skip still needs the peer's own proof.</summary>
    private bool Shared(Dictionary<uint, SidecarPeer> peers, int version)
    {
        if (peers.Count > MaxPeers) return false;
        int remotes = 0, tracked = -1, has = -1;
        long shape = peers.Count;
        SidecarPeer? first = null;
        foreach (var p in peers.Values)
        {
            if (p.Facts.Local || p.Has.Count == 0) continue;  // the hosted client and vanilla peers compare nothing shared
            if (p.Reseed || p.Queue.Count != 0 || p.DefsVersion != version || p.Tracked.Count == 0 || !p.Frames) return false;
            if (first is null)
            {
                first = p;
                tracked = p.Tracked.Count;
                has = p.Has.Count;
            }
            else if (p.Tracked.Count != tracked || p.Has.Count != has) return false;
            remotes++;
            shape = shape * 31 + p.Id * 7 + p.SettledGeneration;
        }
        if (remotes < 2 || (long)tracked * has > PairLimit) return false;
        if (shape == _shape) return _shared;
        _shape = shape;
        _shared = false;
        foreach (var p in peers.Values)
        {
            if (p.Facts.Local || p.Has.Count == 0 || ReferenceEquals(p, first)) continue;
            if (!p.Has.SetEquals(first!.Has)) return false;
            foreach (var (entity, ct) in p.Tracked)
                if (!first.Tracked.TryGetValue(entity, out var other) || other != ct) return false;
        }
        return _shared = true;
    }

    /// <summary>End of a step that completed. Two consecutive admitted steps in which the proof failed (no peer skipped
    /// although the source's samples were unchanged, a fault, or no settled source at all) close the index for a pause
    /// that doubles up to <see cref="LastPause"/> steps. A step whose samples changed is neither: the values moved (the
    /// first step of an index has no baseline yet), and sustained change already stops admission through the busy count.</summary>
    internal void End(long order)
    {
        _open = false;
        _busy = order != _orderAtStart ? Math.Min(2, _busy + 1) : 0;
        if (!_indexed) return;
        if (_overflow || _invalid)
        {
            Drop();
            if (_overflow) Pause();
            return;
        }
        foreach (var lane in _lanes.Values)
        {
            (lane.Previous, lane.Current) = (lane.Current, lane.Previous);
            lane.Current.Clear();
            if (lane.Published) lane.Values = new Dictionary<uint, byte[]>();  // published views are never written again
            else lane.Values.Clear();
            lane.Published = lane.Changed = false;
            lane.Shown = null;
        }
        _warm = true;
        if (SkippedPairs > 0)
        {
            _failures = 0;
            _pauseNext = FirstPause;
        }
        else if (_source is { Scan: { Changed: true, Faulted: false } }) { }
        else if (++_failures >= 2)
        {
            Drop();
            Pause();
        }
    }

    private void Pause()
    {
        _failures = 0;
        _pause = _pauseNext;
        _pauseNext = Math.Min(LastPause, _pauseNext * 2);
    }

    /// <summary>Providers changed or a component test was corrected. During a step the tables stay readable (the step's
    /// memo must not lose samples); no new proof is used or made, and the index is dropped when the step ends.</summary>
    internal void Invalidate()
    {
        if (_open) _invalid = true;
        else Drop();
    }

    private void Drop()
    {
        _invalid = false;
        _warm = false;
        _source = null;
        _failures = 0;
        if (_lanes.Count != 0) _lanes.Clear();
        if (_proofs.Count != 0) _proofs.Clear();
    }

    /// <summary>The peer is gone: its proof, and every reference to it as a source.</summary>
    internal void Forget(uint peer)
    {
        _proofs.Remove(peer);
        if (_source?.Peer.Id == peer) _source = null;
        foreach (var proof in _proofs.Values)
            if (proof.Source?.Id == peer)
            {
                proof.Source = null;
                proof.SourceGeneration = -1;
            }
    }

    // ------------------------------------------------------------------------------------------------- samples ----

    /// <summary>The extension's samples for this step; null when the step's budget ran out (the caller then uses the
    /// core's memo, which holds every sample of the step).</summary>
    internal Lane? LaneOf(ushort ext)
    {
        if (_overflow) return null;
        if (!_lanes.TryGetValue(ext, out var lane)) _lanes[ext] = lane = new Lane();
        if (lane.Step != _step)
        {
            lane.Step = _step;
            lane.Shown = _views.GetValueOrDefault(ext);
        }
        return lane;
    }

    /// <summary>Records a first encounter. An equal payload takes the previous instance, so later comparisons and an
    /// unchanged view are reference checks. False: over budget, nothing recorded (and nothing more this step).</summary>
    internal bool Record(Lane lane, uint entity, bool ok, ref byte[]? value, out Sampled sample)
    {
        var size = value?.Length ?? 0;
        if (_pairs >= PairLimit || size > ByteLimit - _bytes)
        {
            _overflow = true;
            sample = default;
            return false;
        }
        var had = lane.Previous.TryGetValue(entity, out var previous);
        var old = had && previous.Ok ? previous.Value : null;
        if (old is null) lane.Shown?.TryGetValue(entity, out old);
        // The provider wrote a fresh array that nothing else references; an older equal one is never written either.
        if (value is not null && old is not null && !ReferenceEquals(old, value) && old.AsSpan().SequenceEqual(value)) value = old;
        var unchanged = had && previous.Ok == ok && ReferenceEquals(previous.Value, value);
        sample = new Sampled(value, unchanged ? previous.Revision : ++_revision, ok, unchanged);
        lane.Current.Add(entity, sample);
        _pairs++;
        _bytes += size;
        if (ok && value is not null)
        {
            lane.Values.Add(entity, value);
            if (!lane.Changed && (lane.Shown is null || !lane.Shown.TryGetValue(entity, out var shown) || !ReferenceEquals(shown, value)))
                lane.Changed = true;
        }
        return true;
    }

    // -------------------------------------------------------------------------------------------------- proofs ----

    /// <summary>True when the peer's comparison loops would change nothing (see the file header).</summary>
    internal bool TrySkip(SidecarPeer p)
    {
        if (_overflow || _invalid || _source is not { } source || ReferenceEquals(source.Peer, p) ||
            source.Scan.Changed || source.Scan.Faulted || source.Generation != source.Peer.SettledGeneration ||
            !Eligible(p) || !_proofs.TryGetValue(p.Id, out var proof) || !ReferenceEquals(proof.Peer, p) ||
            proof.Generation != p.SettledGeneration || proof.Revision != source.Scan.Revision)
            return false;
        if (!SameInterest(proof, p, source)) return false;
        SkippedPairs += source.Scan.Count;
        return true;
    }

    private bool Eligible(SidecarPeer p) =>
        !p.Reseed && !p.Facts.Local && p.Queue.Count == 0 && p.DefsVersion == _version && p.Frames;

    // Exact, not a hash: walked only when this peer's or the source's generation moved, never on a quiet step.
    private static bool SameInterest(Proof proof, SidecarPeer p, Source source)
    {
        if (ReferenceEquals(proof.Source, source.Peer) && proof.SourceGeneration == source.Generation &&
            proof.MemberGeneration == p.SettledGeneration)
            return proof.Same;
        var theirs = source.Peer;
        var same = p.Tracked.Count == theirs.Tracked.Count && p.Has.SetEquals(theirs.Has);
        if (same)
            foreach (var (entity, ct) in p.Tracked)
                if (!theirs.Tracked.TryGetValue(entity, out var other) || other != ct) { same = false; break; }
        proof.Source = theirs;
        proof.SourceGeneration = source.Generation;
        proof.MemberGeneration = p.SettledGeneration;
        return proof.Same = same;
    }

    /// <summary>After the peer's Flush. <paramref name="generation"/> is the peer's generation before its loops: a
    /// RESYNC or track event from a callback during its own Flush leaves it unsettled.</summary>
    internal void Complete(SidecarPeer p, long generation, in Scan scan)
    {
        if (_overflow || _invalid || generation != p.SettledGeneration || scan.Count == 0 || scan.Faulted || !Eligible(p)) return;
        if (!_proofs.TryGetValue(p.Id, out var proof) || !ReferenceEquals(proof.Peer, p))
        {
            if (_proofs.Count >= MaxPeers && !_proofs.ContainsKey(p.Id)) return;
            _proofs[p.Id] = proof = new Proof(p);
        }
        proof.Generation = generation;
        proof.Revision = scan.Revision;
        _source ??= new Source(p, generation, scan);  // the step's first settled remote peer, in release order
    }

    // ------------------------------------------------------------------------------------------------- publish ----

    /// <summary>The release Publish from the lanes: an extension's view is replaced exactly when the reference would
    /// replace it (a different count or different bytes). False: over budget; the caller publishes from its memo.</summary>
    internal bool TryPublish(ReplicatedExtension[] exts)
    {
        if (_overflow) return false;
        foreach (var ext in exts)
        {
            if (ext.Providers.Count == 0) continue;
            var lane = _lanes.GetValueOrDefault(ext.Id);
            if (lane is not null && lane.Step != _step) lane = null;  // not sampled this step
            var count = lane?.Values.Count ?? 0;
            if (_views.TryGetValue(ext.Id, out var old) && old.Count == count &&
                (lane is null || !lane.Changed || SidecarServerCore.Same(old, lane.Values)))
                continue;
            Dictionary<uint, byte[]> view;
            if (lane is null) view = new Dictionary<uint, byte[]>();
            else
            {
                view = lane.Values;
                lane.Published = true;
            }
            _views[ext.Id] = view;
            ext.Publish(view);
        }
        return true;
    }
}
