// SPDX-License-Identifier: MIT
// Partition reuse for ServerSession (server tick only; KILN_MODVALUES_PARTITIONS=0 turns it off). A transfer's state is
// the canonical rows (definition JSON, value JSON) of every synced definition the character may see. Building them
// parses each owner/partition record and serializes every value again, although most partitions did not change since
// the last transfer. The cache keeps each partition's rows as immutable strings and rebuilds only partitions that
// changed; the state handed to Delta/Encode is a new map per transfer, so the bytes on the wire, the flight, its retry
// bytes and the ACK baseline are exactly what the reference Build would produce.
//
// Why reuse is safe. A partition's rows are a pure function of its stored JSON, the active definitions (one registry
// generation), the character and the world. Rows are reused only when all of them are the same: the stored JSON is read
// again on every capture and compared exactly (another writer may replace a record without moving its revision), the
// generation and world are checked, and a successful canonical Ledger.Save also marks the partition (both sides of a
// move, and Sync=None writes, which change the partition revision that visible siblings carry). Anything uncertain (an
// unknown dirty key, dirty overflow, a budget, a generation moving during the capture) takes the reference Build.
using System.Collections.Immutable;
using System.Text.Json;

namespace Kiln;

internal sealed partial class ServerSession
{
    /// <summary>Partition reuse is on unless KILN_MODVALUES_PARTITIONS=0 (read once per process).</summary>
    internal static readonly bool PartitionCacheDefault = !Off(Environment.GetEnvironmentVariable("KILN_MODVALUES_PARTITIONS"));

    private static bool Off(string? v) => v?.Trim() is { } t && (t == "0" || t.Equals("false", StringComparison.OrdinalIgnoreCase) ||
        t.Equals("off", StringComparison.OrdinalIgnoreCase));

    internal bool PartitionCacheEnabled { get; set; } = PartitionCacheDefault;
    internal int PartitionCacheByteLimit { get; set; } = CanonicalPartitions.AssociationByteLimit;
    private CanonicalPartitions? _partitions;

    /// <summary>What the cache did for this association: partitions read/rebuilt/reused, values serialized, captures that
    /// took the reference Build, retained bytes and marked partitions.</summary>
    internal readonly record struct PartitionWork(long Reads, long Rebuilds, long Reuses, long ValueSerializations,
        long Fallbacks, long RetainedBytes, int Watermarks);
    internal PartitionWork PartitionCacheWork => _partitions?.Work ?? default;

    /// <summary>Drops the cached rows (departure, world change, server stop). A transfer in flight is not affected.</summary>
    internal void ReleasePartitionCache()
    {
        _partitions?.Dispose();
        _partitions = null;
    }

    /// <summary>A pump whose state is the ledger's Visible for this character, through the cache when it is on.
    /// Turning the cache off or on between pumps never captures again, promotes an ACK or changes retry bytes.</summary>
    internal void PumpLedger(DateTime now, Ledger ledger, Action<object> send)
    {
        if (_partitions is not null && (!PartitionCacheEnabled || !ReferenceEquals(_partitions.Ledger, ledger) || ledger.Store.World != World))
            ReleasePartitionCache();
        PumpCore(now, null, ledger, send);
    }

    private Dictionary<string, (string Def, string? Value)> Capture(Ledger ledger)
    {
        if (!PartitionCacheEnabled || ledger.Store.World != World) return Build(ledger.Visible(Character));
        _partitions ??= new CanonicalPartitions(ledger, Character, World);
        if (_dirty.Count >= DirtyLimit || _dirty.Any(k => !ModValueKey.TryParse(k, out _))) _partitions.Invalidate();
        return _partitions.Capture(PartitionCacheByteLimit);
    }

    private sealed class CanonicalPartitions : IDisposable
    {
        // Retained beyond the reference (the flight and ACK maps are the session's either way): rows and the marks of
        // saved partitions, charged conservatively as UTF-16 strings plus row/container overhead.
        internal const int AssociationByteLimit = 4 * 1024 * 1024;
        private const int ProcessByteLimit = 16 * 1024 * 1024;
        private static long _processBytes;
        private readonly CharacterKey _character;
        private readonly Guid _world;
        private readonly record struct Key(Partition Partition, string Owner);
        private sealed record Row(string Key, string Definition, string? Value);
        private sealed record Cached(string? StoredJson, ImmutableArray<Row> Rows, ulong Watermark);
        private Dictionary<Key, Cached> _cached = [];
        // Save marks, not stream wakeups: sending, clearing _dirty and ACKs leave them alone.
        private Dictionary<Key, ulong> _versions = [];
        private ulong _watermark;
        private int _generation = -1;
        private bool _uncertain, _disposed;
        private long _reads, _rebuilds, _reuses, _serializations, _fallbacks, _bytes, _journalBytes;
        internal Ledger Ledger { get; }
        internal PartitionWork Work => new(_reads, _rebuilds, _reuses, _serializations, _fallbacks, _bytes + _journalBytes, _versions.Count);

        internal CanonicalPartitions(Ledger ledger, CharacterKey character, Guid world)
        {
            Ledger = ledger;
            _character = character;
            _world = world;
            ledger.CanonicalSaved += Saved;
        }

        internal void Invalidate() => _uncertain = true;

        private void Saved(Partition p, CharacterKey c, string owner)
        {
            if (_disposed || c != _character || p == Partition.Projection) return;
            var key = new Key(p, owner);
            var added = !_versions.ContainsKey(key);
            var cost = added ? 256L + 2L * owner.Length : 0;
            if (_watermark == ulong.MaxValue || added && _versions.Count >= DirtyLimit ||
                _bytes + _journalBytes + cost > AssociationByteLimit || Interlocked.Read(ref _processBytes) + cost > ProcessByteLimit)
            {
                _uncertain = true;
                return;
            }
            Charge(cost);
            _journalBytes += cost;
            _versions[key] = ++_watermark;
        }

        internal Dictionary<string, (string Def, string? Value)> Capture(int byteLimit)
        {
            byteLimit = Math.Clamp(byteLimit, 0, AssociationByteLimit);
            if (_uncertain || _disposed || _journalBytes > byteLimit || _world == Guid.Empty || Ledger.Store.World != _world || _character.IsNone || _character.IsAccountOnly)
                return Fresh();
            // AllActive may prune unloaded definitions: a generation that moves across the read is uncertain (never label
            // an older definition list with a newer generation).
            var generation = Ledger.Definitions.Version;
            var definitions = Ledger.Definitions.AllActive();
            if (generation != Ledger.Definitions.Version) return Fresh();
            if (generation != _generation)
            {
                ClearRows();
                ClearVersions();
            }
            var groups = definitions.Where(d => d.Sync != ModValueSyncPolicy.None)
                .GroupBy(d => new Key(global::Kiln.Ledger.PartitionOf(d.Persistence), d.Owner)).ToArray();
            if (groups.Length > DirtyLimit) return Fresh();
            var capturedAt = _watermark;
            var next = new Dictionary<Key, Cached>();
            var current = new Dictionary<string, (string Def, string? Value)>(StringComparer.Ordinal);
            long bytes = 0;
            foreach (var group in groups)
            {
                var key = group.Key;
                // The exact stored JSON, not PartitionRevision alone. The projection is never read here.
                var json = Ledger.Store.Read(key.Partition, _character, key.Owner);
                _reads++;
                bytes += 256L + 2L * key.Owner.Length + (json is null ? 0 : 24L + 2L * json.Length);
                if (bytes + _journalBytes > byteLimit) return Fresh();
                var version = _versions.GetValueOrDefault(key);
                Cached entry;
                if (_cached.TryGetValue(key, out var had) && had.Watermark == version && had.StoredJson == json)
                {
                    entry = had;
                    _reuses++;
                }
                else
                {
                    var visible = Ledger.VisiblePartition(_character, key.Partition, group.ToArray(), json);
                    var rows = ImmutableArray.CreateBuilder<Row>(visible.Count);
                    foreach (var (def, value) in visible)
                    {
                        string? canonical = null;
                        if (value is not null)
                        {
                            canonical = JsonSerializer.Serialize(ValueOf(def.Qualified, value), ModValuesWire.Options);
                            _serializations++;
                        }
                        rows.Add(new Row(def.Qualified, def.PublicJson, canonical));
                    }
                    entry = new Cached(json, rows.MoveToImmutable(), version);
                    _rebuilds++;
                }
                // The whole partition goes into a NEW map: absent and held rows disappear with it, and a missing value
                // keeps its definition (Delta's remove-plus-redefine works unchanged).
                foreach (var row in entry.Rows)
                {
                    bytes += 192L + 2L * (row.Key.Length + row.Definition.Length + (row.Value?.Length ?? 0));
                    if (bytes + _journalBytes > byteLimit) return Fresh();
                    // Build lets a later duplicate key win in Visible's order; leave such a list to Build itself.
                    if (!current.TryAdd(row.Key, (row.Definition, row.Value))) return Fresh();
                }
                next.Add(key, entry);
            }
            if (_uncertain || _disposed || capturedAt != _watermark || generation != Ledger.Definitions.Version || Ledger.Store.World != _world ||
                Interlocked.Read(ref _processBytes) - _bytes + bytes > ProcessByteLimit) return Fresh();
            Charge(bytes - _bytes);
            _bytes = bytes;
            _cached = next;
            _generation = generation;
            return current;
        }

        private Dictionary<string, (string Def, string? Value)> Fresh()
        {
            // Forward progress without the cache: the reference Build over a full Visible pass, never a retry or a wait.
            ClearRows();
            ClearVersions();
            _uncertain = false;
            _generation = -1;
            _fallbacks++;
            return Build(Ledger.Visible(_character));
        }

        private static void Charge(long delta)
        {
            if (delta != 0) Interlocked.Add(ref _processBytes, delta);
        }

        private void ClearRows()
        {
            Charge(-_bytes);
            _bytes = 0;
            _cached = [];
        }

        private void ClearVersions()
        {
            Charge(-_journalBytes);
            _journalBytes = 0;
            _versions = [];
            _watermark = 0;
        }

        public void Dispose()
        {
            if (_disposed) return;
            _disposed = true;
            Ledger.CanonicalSaved -= Saved;
            ClearRows();
            ClearVersions();
        }
    }
}
