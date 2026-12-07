// SPDX-License-Identifier: MIT
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using Xunit;

namespace Kiln.Contract.Tests;

/// <summary>Live server, Kiln 0.2.0-dev.31.10: a data-only mod hot-loaded with <c>load</c> (so the last loaded mod), its
/// kiln.mod.json changed, then <c>reload &lt;id&gt;</c>: its data packs were not re-applied. Kiln.Content told kiln.content
/// only the list of loaded mod ids, which a reload of the last mod leaves as it was. It now tells it each mod that was
/// loaded again under the same id (a new load: a new owner), with the reason, over a fake kiln.content table.</summary>
public sealed unsafe class ContentPackReloadTests : FakeTableTest
{
    private static readonly List<string> Calls = [];
    private readonly IModsBackend? _mods = ModsBackend.Current;
    private readonly Mods _list = new();
    private ulong _owner = 500;

    // what kiln.content's status says: the world's registries are ready, and a re-application is queued for its next Pre
    // (pack_mods with a changed list, pack_mod_reloaded: reload_pending)
    private static bool _ready, _pending;
    private static ulong _generation = 1;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeStatus(ContentNative.Status* s)
    {
        s->Ready = (byte)(_ready ? 1 : 0);
        s->ReloadPending = (byte)(_pending ? 1 : 0);
        s->Generation = _generation;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakePackMods(NativeStr json)
    {
        Calls.Add("mods " + json);
        _pending |= _ready;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeReloaded(NativeStr mod, NativeStr reason)
    {
        Calls.Add($"reloaded {mod}: {reason}");
        _pending |= _ready;
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeReloadPacks()
    {
        Calls.Add("reload all");
        return 0;
    }

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static int FakeLabel(ulong owner, NativeStr label) => 0;

    [UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]
    private static uint FakeRevert(ulong owner) => 0;

    private sealed class Mods : IModsBackend
    {
        public ModEntry[] Entries = [];
        public IReadOnlyList<ModEntry> All => Entries;
        public ModSide Side => ModSide.Server;
        public ModEntry? Get(string id) => Array.Find(Entries, e => e.Id == id);
        public ModStats Stats(string id) => default;
        public bool Send(ModContext? sender, string targetId, string method, object? payload) => false;
        public Task<ModOperationResult> Request(ModOperation op, string arg) => throw new NotSupportedException();
        public void Request(ModOperation op, string arg, Action<ModOperationResult> done, ModContext? caller) => throw new NotSupportedException();
    }

    private readonly Dictionary<string, ModContext> _live = new(StringComparer.Ordinal);

    public ContentPackReloadTests()
    {
        Calls.Clear();
        _ready = _pending = false;
        ModsBackend.Current = _list;
    }

    public override void Dispose()
    {
        foreach (var m in _live.Values) m.Retire();  // their OnReady handlers go with them
        ModsBackend.Current = _mods;
        base.Dispose();
    }

    private void Table(bool withReloaded)
    {
        var t = Alloc<ContentNative.Table>();
        var size = withReloaded ? (uint)sizeof(ContentNative.Table) : (uint)Marshal.OffsetOf<ContentNative.Table>(nameof(ContentNative.Table.PackModReloaded));
        t->Header = new ServiceHeader { Size = size, Version = 4 };
        t->GetStatus = &FakeStatus;
        t->PackMods = &FakePackMods;
        t->LabelOwner = &FakeLabel;
        t->RevertOwner = &FakeRevert;
        t->ReloadPacks = &FakeReloadPacks;
        if (withReloaded) t->PackModReloaded = &FakeReloaded;
        Swap(typeof(Content), "_table", Box(t));
        Swap(typeof(Content), "_lastModList", null);
        Swap(typeof(Content), "Loads", new PackModLoads());
    }

    /// <summary>Kiln.Host's load of <paramref name="id"/>: a new context (its own owner) under an Info of its own.</summary>
    private void Load(string id, string version)
    {
        if (_live.Remove(id, out var old)) old.Retire();
        var info = new ModInfo(id, id, version, "/mods/" + id);
        _live[id] = HostAccess.CreateContext(info, _owner++, ".");
    }

    private void Publish(params string[] order) =>
        _list.Entries = order.Select((id, i) => new ModEntry(id, id, _live[id].Info.Version, _live[id].Info.Directory, ModSide.Server,
            ModState.Loaded, null, [], i, _live[id].Info)).ToArray();

    [Fact]
    public void A_reload_of_the_last_loaded_mod_re_applies_its_packs_with_the_reason()
    {
        Table(withReloaded: true);
        Load("other", "1.0.0");
        Load("skilltest", "1.0.0");
        Publish("other", "skilltest");
        Content.SyncMods();
        Assert.Equal(["mods [\"other\",\"skilltest\"]"], Calls);
        Calls.Clear();
        Content.SyncMods();
        Assert.Empty(Calls);  // nothing changed: nothing sent

        // control command `reload skilltest`: the same id in the same place, a new load, a new version on disk
        Load("skilltest", "1.0.1");
        Publish("other", "skilltest");
        Content.OnModReloaded(Reloaded("skilltest", "1.0.1"));
        Content.SyncMods();
        Assert.Equal(["reloaded skilltest: was reloaded (1.0.0 -> 1.0.1)"], Calls);  // the list is the same: no pack_mods
        Calls.Clear();
        Content.SyncMods();
        Assert.Empty(Calls);  // once
    }

    [Fact]
    public void An_unload_and_a_load_between_two_syncs_re_apply_too()
    {
        Table(withReloaded: true);
        Load("skilltest", "1.0.0");
        Publish("skilltest");
        Content.SyncMods();
        Calls.Clear();
        Load("skilltest", "2.0.0");  // `unload skilltest`, then `load skilltest` with a new version, within 25 steps
        Publish("skilltest");
        Content.SyncMods();
        Assert.Equal(["reloaded skilltest: was unloaded and loaded again (1.0.0 -> 2.0.0)"], Calls);
    }

    [Fact]
    public void A_reload_names_the_dependents_it_reloaded_with()
    {
        Table(withReloaded: true);
        Load("lib", "1.0.0");
        Load("pack", "1.0.0");
        Publish("lib", "pack");
        Content.SyncMods();
        Calls.Clear();
        Load("lib", "1.0.0");
        Load("pack", "1.0.0");
        Publish("lib", "pack");
        Content.OnModReloaded(Reloaded("lib", "1.0.0", "pack"));
        Content.SyncMods();
        Assert.Equal(["reloaded lib: was reloaded (1.0.0)", "reloaded pack: was reloaded with lib (1.0.0)"], Calls);
    }

    // registry-fixes item 2 (review-registry-reload Q1): Kiln.Host loads a reloaded mod after the mods that stay (its load index
    // moves to the end), but its data packs keep the place they had: before, kiln.content got the list by load index, so the
    // reloaded mod's pack layers applied after every other mod's and a field two packs set could switch winners until the next
    // start. The registry stage's recompose keeps the start's order too.
    [Fact]
    public void A_reloaded_mod_keeps_its_place_in_the_data_pack_order()
    {
        Table(withReloaded: true);
        Load("a", "1.0.0");
        Load("b", "1.0.0");
        Publish("a", "b");
        Content.SyncMods();
        Calls.Clear();
        Load("a", "1.0.0");  // a reload appends the mod behind the others in Kiln.Host's load order
        Publish("b", "a");
        Content.OnModReloaded(Reloaded("a", "1.0.0"));
        Content.SyncMods();
        Assert.Equal(["reloaded a: was reloaded (1.0.0)"], Calls);  // the pack list is the start's: a before b
    }

    // An unload and a later load put a mod back in its place; a mod first loaded after the start goes after the others, and a
    // reload of it keeps that place.
    [Fact]
    public void A_mod_loaded_again_goes_back_to_its_place_and_a_new_one_goes_last()
    {
        Table(withReloaded: true);
        Load("a", "1.0.0");
        Load("b", "1.0.0");
        Load("c", "1.0.0");
        Publish("a", "b", "c");
        Content.SyncMods();
        Calls.Clear();
        Publish("b", "c");  // `unload a`
        Content.SyncMods();
        Assert.Equal(["mods [\"b\",\"c\"]"], Calls);
        Calls.Clear();
        Load("a", "1.0.1");  // `load a`: last in Kiln.Host's order, first in the packs' as at the start
        Load("late", "1.0.0");  // hot-loaded after the start: after every mod the start had
        Publish("b", "c", "a", "late");
        Content.SyncMods();
        Assert.Equal(["mods [\"a\",\"b\",\"c\",\"late\"]"], Calls);
        Calls.Clear();
        Load("late", "1.0.1");
        Load("b", "1.0.1");
        Publish("c", "a", "late", "b");  // `reload late`, then `reload b`
        Content.OnModReloaded(Reloaded("late", "1.0.1"));
        Content.OnModReloaded(Reloaded("b", "1.0.1"));
        Content.SyncMods();
        Assert.Equal(["reloaded b: was reloaded (1.0.0 -> 1.0.1)", "reloaded late: was reloaded (1.0.0 -> 1.0.1)"], Calls);
    }

    [Fact]
    public void An_older_kiln_content_without_the_slot_re_applies_every_pack()
    {
        Table(withReloaded: false);
        Load("skilltest", "1.0.0");
        Publish("skilltest");
        Content.SyncMods();
        Calls.Clear();
        Load("skilltest", "1.0.1");
        Publish("skilltest");
        Content.SyncMods();
        Assert.Equal(["reload all"], Calls);
    }

    [Fact]
    public void An_older_kiln_content_re_applies_once_for_a_reload_with_dependents()
    {
        Table(withReloaded: false);
        Load("lib", "1.0.0");
        Load("pack", "1.0.0");
        Publish("lib", "pack");
        Content.SyncMods();
        Calls.Clear();
        Load("lib", "1.0.0");
        Load("pack", "1.0.0");
        Publish("lib", "pack");
        Content.OnModReloaded(Reloaded("lib", "1.0.0", "pack"));
        Content.SyncMods();
        Assert.Equal(["reload all"], Calls);  // one re-application of every pack covers both mods, not one per mod
    }

    [Fact]
    public void An_older_kiln_content_whose_list_changed_re_applies_from_the_list_alone()
    {
        Table(withReloaded: false);
        Load("a", "1.0.0");
        Load("b", "1.0.0");
        Publish("a", "b");
        Content.SyncMods();
        Calls.Clear();
        Load("a", "1.0.0");
        Load("c", "1.0.0");  // a reload of a and a new mod c between two looks: the list changes (c)
        Publish("b", "a", "c");
        Content.OnModReloaded(Reloaded("a", "1.0.0"));
        Content.SyncMods();
        Assert.Equal(["mods [\"a\",\"b\",\"c\"]"], Calls);  // pack_mods re-applies at the next Pre: a ReloadPacks now would be a second one
    }

    // fix-reload-onready (lab 32.25): a mod loaded again with no data packs, its Content.OnReady handler never ran until the next
    // Content.ReloadPacks. The handler was posted to the next tick, which saw kiln.content's re-application queued (the reload
    // it had just been told about) and left the handler to it; kiln.content's next Pre drops the queue without applying anything
    // for a mod without packs, so no ready dispatch came.
    [Fact]
    public void A_reloaded_mod_without_data_packs_gets_its_OnReady_handler_after_kiln_content_looked()
    {
        var ran = StartReloadedMod();
        Step();  // the mod's scheduled work: Kiln.Content tells kiln.content the mod was loaded again (a re-application is queued)
        Assert.Equal(["reloaded lab: was reloaded (1.0.0 -> 1.0.1)"], Calls);
        Assert.Empty(ran);
        NativePre(applies: false);  // kiln.content's Pre: the mod has no packs, now or before: nothing is re-applied, no ready
        Assert.Empty(ran);
        Step();
        Assert.Equal([false], ran);  // the handler ran, as for any mod loaded after the world
        Step();
        Step();
        Assert.Equal([false], ran);  // once
    }

    [Fact]
    public void A_reloaded_mod_with_data_packs_runs_its_OnReady_handler_once_in_the_re_application()
    {
        var ran = StartReloadedMod();
        Step();
        NativePre(applies: true);  // the mod has packs: they apply again, then every handler runs (Reload true)
        Assert.Equal([true], ran);
        Step();
        Step();
        Assert.Equal([true], ran);  // the scheduled check saw the re-application and left it at that
    }

    [Fact]
    public void A_handler_a_re_application_already_ran_is_not_run_again_at_the_next_tick()
    {
        var ran = StartReloadedMod();
        Content.SyncMods();  // Kiln.Content's own tick looked first: the reload is told, a re-application is queued
        NativePre(applies: true);
        Assert.Equal([true], ran);
        Step();  // the scheduled work of OnReady: nothing queued now, but the dispatch has already run the handler
        Assert.Equal([true], ran);
    }

    // review-reload-onready: the world stops while the check waits on kiln.content (world_reset empties its queue): the
    // handler is not run against registries that are gone, only by the next world's load, once.
    [Fact]
    public void A_world_that_stops_while_the_check_waits_runs_the_handler_at_the_next_world_load_only()
    {
        var ran = StartReloadedMod();
        Step();  // the reload is told: a re-application is queued, the check waits a tick
        _ready = _pending = false;  // the world stops: kiln.content's world_reset drops its queue
        Step();
        Assert.Empty(ran);  // not against a world that is gone
        _ready = true;
        Content.Dispatch(++_generation, reload: false);  // the next world's load
        Assert.Equal([false], ran);
        Step();
        Step();
        Assert.Equal([false], ran);  // once
    }

    /// <summary>The registries are ready; <c>lab</c> (no data packs) is loaded again and registers an OnReady handler. Every
    /// call of the handler is noted as its event's Reload.</summary>
    private List<bool> StartReloadedMod()
    {
        Table(withReloaded: true);
        _ready = true;
        Load("lab", "1.0.0");
        Publish("lab");
        Content.SyncMods();
        Calls.Clear();
        _pending = false;
        Load("lab", "1.0.1");  // `mod_reload lab`
        Publish("lab");
        var ran = new List<bool>();
        HostAccess.Current = _live["lab"];  // OnLoad of the new load
        Content.OnReady(e => ran.Add(e.Reload));
        Content.OnModReloaded(Reloaded("lab", "1.0.1"));
        return ran;
    }

    /// <summary>One step's scheduled mod work (what was queued before it began), as the host runs it.</summary>
    private void Step()
    {
        var mod = _live["lab"];
        Action[] work;
        lock (mod.PendingLock)
        {
            work = mod.Pending.ToArray();
            mod.Pending.Clear();
        }
        var previous = HostAccess.Current;
        HostAccess.Current = mod;
        try
        {
            foreach (var w in work) w();
        }
        finally
        {
            HostAccess.Current = previous;
        }
    }

    /// <summary>kiln.content's Pre with a re-application queued: <paramref name="applies"/> false = the reloaded mod has no
    /// packs, so it drops the queue and applies nothing (no ready callbacks); true = it applies and runs them.</summary>
    private static void NativePre(bool applies)
    {
        var queued = _pending;
        _pending = false;
        if (!queued || !applies) return;
        _generation++;
        Content.Dispatch(_generation, reload: true);
    }

    private static ModReloadedEvent Reloaded(string id, string version, params string[] cascade) => new(id, version, true, cascade);
}
