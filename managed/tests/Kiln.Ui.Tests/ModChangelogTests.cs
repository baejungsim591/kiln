// SPDX-License-Identifier: MIT
// "What's new" after a mod updates (ModChangelog.cs, ModChangelogScreen.cs; docs/kiln/modding/manifest.md "changelog"): which
// mods count, what the plan shows and what it records silently (first start, same version, a downgrade, muted, the Kiln
// setting off, no notes in range), the seen-state file (round trip, a bad file set aside, a newer format left alone, the cap
// of 4,096 mods, an atomic write), and when the window opens and what closing it does (the main menu only, nothing else of
// Kiln's up; leaving the main menu closes it without counting it as read). No game: fakes for the mod list, the screens, the
// window, the clock and the worker.
using System.Text.Json;
using Xunit;

namespace Kiln.ModChangelogTests;

internal static class Make
{
    public static ModChangelogEntry Entry(string version, string? date = null, params string[] notes) =>
        new(version, date, notes.Length == 0 ? ["A note."] : notes);

    public static ModChangelogInput Mod(string id, string version, IReadOnlyList<ModChangelogEntry>? log = null, ModState state = ModState.Loaded,
        string? error = null, string? name = null) =>
        new(id, name ?? id, version, log ?? [], state, error);

    public static Dictionary<string, ModChangelogRecord> Seen(params (string Id, string Seen, bool Muted)[] records) =>
        records.ToDictionary(r => r.Id, r => new ModChangelogRecord(r.Seen, r.Muted, 1000));
}

public sealed class ModChangelogPlanTests
{
    private static readonly ModChangelogEntry[] Log =
    [
        Make.Entry("1.4.0", "2026-12-07", "Fourth."), Make.Entry("1.3.0", null, "Third."), Make.Entry("1.2.0", null, "Second."),
        Make.Entry("1.1.0", null, "First."),
    ];

    [Fact]
    public void No_record_is_a_silent_baseline()
    {
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.4.0", Log)], Make.Seen(), globalOn: true);
        Assert.Empty(plan.Show);
        Assert.Equal("1.4.0", Assert.Single(plan.SilentUpdates).Value);
        Assert.Equal("alpha", plan.SilentUpdates.Keys.Single());
    }

    [Fact]
    public void A_seen_version_that_does_not_parse_is_a_silent_baseline()
    {
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.4.0", Log)], Make.Seen(("alpha", "not a version", false)), globalOn: true);
        Assert.Empty(plan.Show);
        Assert.Equal("1.4.0", plan.SilentUpdates["alpha"]);
    }

    [Fact]
    public void The_same_version_changes_nothing()
    {
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.4.0", Log)], Make.Seen(("alpha", "1.4.0", false)), globalOn: true);
        Assert.Empty(plan.Show);
        Assert.Empty(plan.SilentUpdates);
        // build metadata is never compared
        plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.4.0+b2", Log)], Make.Seen(("alpha", "1.4.0+b1", false)), globalOn: true);
        Assert.Empty(plan.Show);
        Assert.Empty(plan.SilentUpdates);
    }

    [Fact]
    public void A_downgrade_changes_nothing_and_the_higher_version_stays_recorded()
    {
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.2.0", Log)], Make.Seen(("alpha", "1.4.0", false)), globalOn: true);
        Assert.Empty(plan.Show);
        Assert.Empty(plan.SilentUpdates);
    }

    [Fact]
    public void An_update_shows_the_entries_after_the_seen_version_up_to_the_current_one_newest_first()
    {
        // 1.1.0 is already read; 1.5.0 is the author's note for a version this install does not have
        ModChangelogEntry[] log = [.. Log, Make.Entry("1.5.0", null, "Not here yet.")];
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.4.0", log)], Make.Seen(("alpha", "1.1.0", false)), globalOn: true);
        var show = Assert.Single(plan.Show);
        Assert.Equal(("alpha", "alpha", "1.1.0", "1.4.0"), (show.Id, show.Name, show.From, show.To));
        Assert.Equal(["1.4.0", "1.3.0", "1.2.0"], show.Entries.Select(e => e.Version));
        Assert.Equal(0, show.Older);
        Assert.Empty(plan.SilentUpdates);  // written when the player closes the window, not before
    }

    [Fact]
    public void An_update_with_no_entry_in_range_is_recorded_silently()
    {
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.6.0", Log)], Make.Seen(("alpha", "1.4.0", false)), globalOn: true);
        Assert.Empty(plan.Show);
        Assert.Equal("1.6.0", plan.SilentUpdates["alpha"]);
        plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.6.0", [])], Make.Seen(("alpha", "1.0.0", false)), globalOn: true);
        Assert.Empty(plan.Show);
        Assert.Equal("1.6.0", plan.SilentUpdates["alpha"]);
    }

    [Fact]
    public void A_muted_mod_and_the_Kiln_setting_off_are_recorded_silently()
    {
        var seen = Make.Seen(("alpha", "1.1.0", true), ("beta", "1.1.0", false));
        var mods = new[] { Make.Mod("alpha", "1.4.0", Log), Make.Mod("beta", "1.4.0", Log) };
        var plan = ModChangelogPlan.Make(mods, seen, globalOn: true);
        Assert.Equal(["beta"], plan.Show.Select(s => s.Id));
        Assert.Equal(["alpha"], plan.SilentUpdates.Keys);
        Assert.Equal("1.4.0", plan.SilentUpdates["alpha"]);
        plan = ModChangelogPlan.Make(mods, seen, globalOn: false);
        Assert.Empty(plan.Show);
        Assert.Equal(["alpha", "beta"], plan.SilentUpdates.Keys.Order());
    }

    [Fact]
    public void Pre_release_versions_are_ordered_as_semver_does()
    {
        ModChangelogEntry[] log =
        [
            Make.Entry("1.0.0-beta.1"), Make.Entry("1.0.0-beta.2"), Make.Entry("1.0.0-rc.1"), Make.Entry("1.0.0"), Make.Entry("1.0.1"),
        ];
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.0.0", log)], Make.Seen(("alpha", "1.0.0-beta.2", false)), globalOn: true);
        var show = Assert.Single(plan.Show);
        Assert.Equal(["1.0.0", "1.0.0-rc.1"], show.Entries.Select(e => e.Version));
    }

    [Fact]
    public void At_most_ten_entries_show_and_the_older_ones_are_counted()
    {
        var log = Enumerable.Range(1, 14).Select(i => Make.Entry($"1.{i}.0")).ToArray();
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.14.0", log)], Make.Seen(("alpha", "1.0.0", false)), globalOn: true);
        var show = Assert.Single(plan.Show);
        Assert.Equal(ModChangelogPlan.MaxEntriesPerMod, show.Entries.Count);
        Assert.Equal("1.14.0", show.Entries[0].Version);
        Assert.Equal("1.5.0", show.Entries[^1].Version);
        Assert.Equal(4, show.Older);
    }

    [Fact]
    public void Mods_are_ordered_by_name_then_id()
    {
        var seen = Make.Seen(("m1", "1.0.0", false), ("m2", "1.0.0", false), ("m3", "1.0.0", false), ("m4", "1.0.0", false));
        var plan = ModChangelogPlan.Make(
        [
            Make.Mod("m1", "1.1.0", [Make.Entry("1.1.0")], name: "zebra"), Make.Mod("m2", "1.1.0", [Make.Entry("1.1.0")], name: "Apple"),
            Make.Mod("m4", "1.1.0", [Make.Entry("1.1.0")], name: "apple"), Make.Mod("m3", "1.1.0", [Make.Entry("1.1.0")], name: "Mango"),
        ], seen, globalOn: true);
        Assert.Equal(["m2", "m4", "m3", "m1"], plan.Show.Select(s => s.Id));
    }

    [Theory]
    [InlineData(ModState.Loaded, null, true)]
    [InlineData(ModState.Skipped, ModChangelogPlan.HostedWaiting, true)]
    [InlineData(ModState.Skipped, "side 'server': not loaded on a client (kiln.json mods.hosted is false)", false)]
    [InlineData(ModState.Skipped, "disabled by the launcher's profile", false)]
    [InlineData(ModState.Failed, "threw in OnLoad", false)]
    [InlineData(ModState.Disabled, "too many exceptions", false)]
    [InlineData(ModState.Unloaded, null, false)]
    [InlineData(ModState.Pending, null, false)]
    public void Only_loaded_mods_and_hosted_waiting_ones_count(ModState state, string? error, bool counts)
    {
        var mod = Make.Mod("alpha", "1.4.0", Log, state, error);
        Assert.Equal(counts, ModChangelogPlan.Counts(mod));
        var plan = ModChangelogPlan.Make([mod], Make.Seen(("alpha", "1.1.0", false)), globalOn: true);
        // a mod that does not count is not looked at and its record is not changed
        Assert.Equal(counts ? 1 : 0, plan.Show.Count);
        Assert.Empty(plan.SilentUpdates);
    }

    [Fact]
    public void A_mod_whose_version_does_not_parse_is_not_looked_at()
    {
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "not a version", Log)], Make.Seen(), globalOn: true);
        Assert.Empty(plan.Show);
        Assert.Empty(plan.SilentUpdates);
    }

    [Fact]
    public void Entries_with_a_version_that_does_not_parse_are_skipped()
    {
        ModChangelogEntry[] log = [Make.Entry("garbage"), Make.Entry("1.2.0")];
        var plan = ModChangelogPlan.Make([Make.Mod("alpha", "1.2.0", log)], Make.Seen(("alpha", "1.0.0", false)), globalOn: true);
        Assert.Equal(["1.2.0"], Assert.Single(plan.Show).Entries.Select(e => e.Version));
    }

    [Fact]
    public void Input_is_made_from_a_mod_only_when_its_manifest_was_read()
    {
        var info = new ModInfo("alpha", "Alpha", "1.4.0", "/mods/alpha") { Changelog = Log };
        Assert.Null(ModChangelogInput.Of("alpha", "Alpha", ModState.Loaded, null, null));
        var input = ModChangelogInput.Of("alpha", "Alpha", ModState.Loaded, null, info)!;
        Assert.Equal(("alpha", "Alpha", "1.4.0", 4, ModState.Loaded), (input.Id, input.Name, input.Version, input.Changelog.Count, input.State));
        // a name the manifest has none of is the id
        Assert.Equal("alpha", ModChangelogInput.Of("alpha", " ", ModState.Loaded, null, info)!.Name);
    }

    [Fact]
    public void The_hosted_waiting_reason_is_the_one_the_host_writes()
    {
        Assert.Equal("side 'server': loads while this client hosts a world", ModChangelogPlan.HostedWaiting);
    }
}

public sealed class ModChangelogSeenTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "kiln-changelog-" + Guid.NewGuid().ToString("N"));
    private long _clock = 1000;

    public ModChangelogSeenTests() => Directory.CreateDirectory(_dir);

    public void Dispose()
    {
        try { Directory.Delete(_dir, true); }
        catch (IOException) { }
    }

    private string File_ => Path.Combine(_dir, ModChangelogSeen.FileName);

    private ModChangelogSeen Store(string? path = null) => new(() => path ?? File_, () => _clock);

    private static ModChangelogChange Change(string id, string seen, bool? muted = null) => new(id, seen, muted);

    [Fact]
    public void A_missing_file_is_an_empty_store_that_writes_nothing_until_asked()
    {
        var store = Store();
        store.EnsureLoaded();
        Assert.Empty(store.Records);
        Assert.False(store.ReadOnly);
        Assert.False(File.Exists(File_));
    }

    [Fact]
    public void The_seen_state_round_trips_through_the_file()
    {
        var store = Store();
        store.EnsureLoaded();
        Assert.True(store.Update([Change("alpha", "1.2.0"), Change("beta", "2.0.0", true)]));
        var again = Store();
        again.EnsureLoaded();
        Assert.Equal(new ModChangelogRecord("1.2.0", false, 1000), again.Records["alpha"]);
        Assert.Equal(new ModChangelogRecord("2.0.0", true, 1000), again.Records["beta"]);
        // "muted" is only written when true; the file says its format
        using var doc = JsonDocument.Parse(File.ReadAllText(File_));
        Assert.Equal(1, doc.RootElement.GetProperty("format").GetInt32());
        var mods = doc.RootElement.GetProperty("mods");
        Assert.False(mods.GetProperty("alpha").TryGetProperty("muted", out _));
        Assert.True(mods.GetProperty("beta").GetProperty("muted").GetBoolean());
        Assert.Equal("1.2.0", mods.GetProperty("alpha").GetProperty("seen").GetString());
        Assert.Equal(1000, mods.GetProperty("alpha").GetProperty("at").GetInt64());
    }

    [Fact]
    public void An_update_keeps_the_mute_unless_it_says_otherwise()
    {
        var store = Store();
        store.EnsureLoaded();
        store.Update([Change("beta", "1.0.0", true)]);
        _clock = 2000;
        store.Update([Change("beta", "1.1.0")]);
        Assert.Equal(new ModChangelogRecord("1.1.0", true, 2000), store.Records["beta"]);
        store.Update([Change("beta", "1.2.0", false)]);
        Assert.Equal(new ModChangelogRecord("1.2.0", false, 2000), store.Records["beta"]);
        Assert.DoesNotContain("muted", File.ReadAllText(File_));
    }

    [Fact]
    public void A_file_that_is_not_json_is_set_aside_and_the_store_starts_empty()
    {
        File.WriteAllText(File_, "{ this is not json");
        var store = Store();
        store.EnsureLoaded();
        Assert.Empty(store.Records);
        Assert.False(store.ReadOnly);
        Assert.Equal("{ this is not json", File.ReadAllText(File_ + ".bad"));
        Assert.True(store.Update([Change("alpha", "1.0.0")]));
        using var doc = JsonDocument.Parse(File.ReadAllText(File_));
        Assert.True(doc.RootElement.GetProperty("mods").TryGetProperty("alpha", out _));
    }

    [Fact]
    public void A_file_that_is_not_an_object_is_set_aside_too()
    {
        File.WriteAllText(File_, "[1, 2]");
        var store = Store();
        store.EnsureLoaded();
        Assert.Empty(store.Records);
        Assert.True(File.Exists(File_ + ".bad"));
    }

    [Fact]
    public void A_file_over_one_mebibyte_reads_as_empty_and_is_set_aside()
    {
        File.WriteAllText(File_, "{\"format\":1,\"mods\":{\"alpha\":{\"seen\":\"1.0.0\"}}}" + new string(' ', ModChangelogSeen.MaxBytes + 1));
        var store = Store();
        store.EnsureLoaded();
        Assert.Empty(store.Records);
        Assert.True(File.Exists(File_ + ".bad"));
    }

    [Fact]
    public void A_newer_format_is_read_for_what_this_Kiln_understands_and_never_written_over()
    {
        const string text = "{\"format\":2,\"mods\":{\"alpha\":{\"seen\":\"1.0.0\",\"future\":true},\"zeta\":7}}";
        File.WriteAllText(File_, text);
        var store = Store();
        store.EnsureLoaded();
        Assert.True(store.ReadOnly);
        Assert.Equal("1.0.0", store.Records["alpha"].Seen);
        Assert.False(store.Update([Change("alpha", "1.5.0")]));
        Assert.Equal(text, File.ReadAllText(File_));
        Assert.Equal("1.5.0", store.Records["alpha"].Seen);  // this start still knows it
        Assert.False(File.Exists(File_ + ".bad"));
    }

    [Fact]
    public void A_folder_where_the_file_should_be_reads_as_empty_and_a_write_that_cannot_land_fails_quietly()
    {
        Directory.CreateDirectory(File_);
        var store = Store();
        store.EnsureLoaded();
        Assert.Empty(store.Records);
        Assert.False(store.Update([Change("alpha", "1.0.0")]));  // logged, never thrown
        Assert.True(Directory.Exists(File_));
        Assert.Equal("1.0.0", store.Records["alpha"].Seen);
    }

    [Fact]
    public void Only_ids_a_mod_can_have_are_read_and_written()
    {
        var long65 = new string('a', 65);
        File.WriteAllText(File_, "{\"format\":1,\"mods\":{\"ok-id.1\":{\"seen\":\"1.0.0\"},\"Bad Id\":{\"seen\":\"1.0.0\"},\"UPPER\":{\"seen\":\"1.0.0\"}," +
                                 "\"-lead\":{\"seen\":\"1.0.0\"},\"" + long65 + "\":{\"seen\":\"1.0.0\"},\"noseen\":{},\"number\":{\"seen\":4},\"notobject\":3}}");
        var store = Store();
        store.EnsureLoaded();
        Assert.Equal(["ok-id.1"], store.Records.Keys);
        store.Update([Change("also bad", "1.0.0"), Change("fine", "1.0.0")]);
        Assert.Equal(["fine", "ok-id.1"], store.Records.Keys.Order());
        Assert.DoesNotContain("also bad", File.ReadAllText(File_));
    }

    [Fact]
    public void A_text_in_the_file_that_is_no_text_drops_that_record_alone()
    {
        // half a surrogate pair is JSON, but System.Text.Json throws on reading it as a string: that mod starts from a baseline,
        // the others are read, and the file is written again as usual (before: the read threw, every start, and nothing showed)
        File.WriteAllText(File_, "{\"format\":1,\"mods\":{\"alpha\":{\"seen\":\"1.0.0\\ud800\"},\"be\\ud800ta\":{\"seen\":\"1.0.0\"},\"gamma\":{\"seen\":\"2.0.0\"}}}");
        var store = Store();
        store.EnsureLoaded();
        Assert.Equal(["gamma"], store.Records.Keys);
        Assert.True(store.Update([Change("alpha", "1.1.0")]));
        var again = Store();
        again.EnsureLoaded();
        Assert.Equal(["alpha", "gamma"], again.Records.Keys.Order());
    }

    [Fact]
    public void A_seen_text_that_is_not_a_version_is_kept_for_the_plan_to_baseline()
    {
        File.WriteAllText(File_, "{\"format\":1,\"mods\":{\"alpha\":{\"seen\":\"soon\",\"muted\":true,\"at\":\"x\"}}}");
        var store = Store();
        store.EnsureLoaded();
        Assert.Equal(new ModChangelogRecord("soon", true, 0), store.Records["alpha"]);
    }

    [Fact]
    public void At_most_4096_mods_are_kept_and_the_least_recently_written_go_first()
    {
        var store = Store();
        store.EnsureLoaded();
        _clock = 100;
        store.Update(Enumerable.Range(0, ModChangelogSeen.MaxMods).Select(i => Change("m" + i.ToString("0000"), "1.0.0")));
        Assert.Equal(ModChangelogSeen.MaxMods, store.Records.Count);
        _clock = 200;
        store.Update(Enumerable.Range(0, 5).Select(i => Change("new" + i, "1.0.0")));
        Assert.Equal(ModChangelogSeen.MaxMods, store.Records.Count);
        for (var i = 0; i < 5; i++) Assert.True(store.Records.ContainsKey("new" + i));
        // the five oldest of the first batch (ties by id) are the ones that went
        for (var i = 0; i < 5; i++) Assert.False(store.Records.ContainsKey("m" + i.ToString("0000")));
        Assert.True(store.Records.ContainsKey("m0005"));
        var again = Store();
        again.EnsureLoaded();
        Assert.Equal(ModChangelogSeen.MaxMods, again.Records.Count);
    }

    [Fact]
    public void A_file_with_more_than_the_cap_is_cut_when_read()
    {
        var mods = string.Join(",", Enumerable.Range(0, ModChangelogSeen.MaxMods + 3).Select(i => $"\"m{i:0000}\":{{\"seen\":\"1.0.0\",\"at\":{i}}}"));
        File.WriteAllText(File_, "{\"format\":1,\"mods\":{" + mods + "}}");
        var store = Store();
        store.EnsureLoaded();
        Assert.Equal(ModChangelogSeen.MaxMods, store.Records.Count);
        Assert.False(store.Records.ContainsKey("m0000"));
        Assert.True(store.Records.ContainsKey("m0003"));
    }

    [Fact]
    public void A_write_puts_a_whole_new_file_in_place_and_leaves_no_temporary_file()
    {
        var store = Store();
        store.EnsureLoaded();
        store.Update([Change("alpha", "1.0.0")]);
        store.Update([Change("alpha", "1.1.0"), Change("beta", "0.1.0")]);
        Assert.Equal([File_], Directory.GetFiles(_dir));
    }

    [Fact]
    public void A_write_that_fails_is_tried_again_by_the_next_one()
    {
        var blocker = Path.Combine(_dir, "state");
        File.WriteAllText(blocker, "a file where the folder should be");
        var path = Path.Combine(blocker, ModChangelogSeen.FileName);
        var store = Store(path);
        store.EnsureLoaded();
        Assert.False(store.Update([Change("alpha", "1.0.0")]));  // logged, never thrown
        Assert.Equal("1.0.0", store.Records["alpha"].Seen);
        File.Delete(blocker);
        Assert.True(store.Update([Change("beta", "2.0.0")]));
        var again = Store(path);
        again.EnsureLoaded();
        Assert.Equal(["alpha", "beta"], again.Records.Keys.Order());
    }

    [Fact]
    public async Task Muting_shows_at_once_and_is_written_without_changing_what_was_seen()
    {
        var seed = Store();
        seed.EnsureLoaded();
        seed.Update([Change("alpha", "1.0.0")]);
        var store = Store();
        var done = store.SetMuted("alpha", true, "1.2.0");
        Assert.True(store.IsMuted("alpha"));  // before the file is even read
        await done;
        Assert.True(store.IsMuted("alpha"));
        var again = Store();
        again.EnsureLoaded();
        Assert.Equal(new ModChangelogRecord("1.0.0", true, again.Records["alpha"].At), again.Records["alpha"]);  // seen is still 1.0.0
        await store.SetMuted("alpha", false, "1.2.0");
        Assert.False(store.IsMuted("alpha"));
        Assert.DoesNotContain("muted", File.ReadAllText(File_));
    }

    [Fact]
    public async Task Muting_a_mod_with_no_record_starts_one_at_its_current_version()
    {
        var store = Store();
        await store.SetMuted("gamma", true, "3.1");
        var again = Store();
        again.EnsureLoaded();
        Assert.Equal("3.1.0", again.Records["gamma"].Seen);
        Assert.True(again.Records["gamma"].Muted);
        // a version that is none: the choice is kept for this start, no record is invented
        await store.SetMuted("delta", true, "soon");
        Assert.True(store.IsMuted("delta"));
        again = Store();
        again.EnsureLoaded();
        Assert.False(again.Records.ContainsKey("delta"));
    }

    [Fact]
    public async Task Want_reads_the_file_on_a_worker_once()
    {
        Store().Update([Change("alpha", "1.0.0", true)]);
        var store = Store();
        Assert.False(store.IsMuted("alpha"));  // not read yet: nothing is asked of the disk on the caller's thread
        store.Want();
        store.Want();
        for (var i = 0; i < 200 && !store.IsMuted("alpha"); i++) await Task.Delay(25);
        Assert.True(store.IsMuted("alpha"));
    }
}

internal sealed class FakeWindow : IChangelogWindow
{
    public IReadOnlyList<ModChangelogShow> Show { get; }
    public int Opens { get; private set; }
    public bool Disposed { get; private set; }
    public bool IsOpen { get; private set; }
    public Dictionary<string, bool> Boxes { get; } = [];
    public event Action? Closed;

    public FakeWindow(IReadOnlyList<ModChangelogShow> show) => Show = show;

    public IReadOnlyDictionary<string, bool> Muted => Boxes;

    public void Open()
    {
        if (IsOpen) return;
        IsOpen = true;
        Opens++;
    }

    public void Close()
    {
        if (!IsOpen) return;
        IsOpen = false;
        Closed?.Invoke();
    }

    public void Dispose() => Disposed = true;
}

internal sealed class FakeTicks
{
    public int Added { get; private set; }
    public int Removed { get; private set; }
    public Action? Run { get; private set; }

    public IDisposable Add(Action tick)
    {
        Added++;
        Run = tick;
        return new Handle(this);
    }

    private sealed class Handle(FakeTicks ticks) : IDisposable
    {
        private bool _done;

        public void Dispose()
        {
            if (_done) return;
            _done = true;
            ticks.Removed++;
        }
    }
}

public sealed class ModChangelogNoticeTests : IDisposable
{
    private readonly string _dir = Path.Combine(Path.GetTempPath(), "kiln-changelog-notice-" + Guid.NewGuid().ToString("N"));
    private readonly ModChangelogSeen _store;
    private readonly FakeTicks _ticks = new();
    private readonly List<FakeWindow> _windows = [];
    private readonly List<string> _log = [];
    private long _now;

    // the screens as Kiln.Ui reads them
    private bool _known = true, _menuOpen;
    private ScreenKind _kind = ScreenKind.MainMenu;
    private int _openScreens;
    private string? _off;
    private bool _globalOn = true, _modsLoaded = true;
    private int _modsRead;
    private IReadOnlyList<ModChangelogInput> _mods = [];
    private Func<IReadOnlyList<ModChangelogShow>, IChangelogWindow>? _window;

    public ModChangelogNoticeTests()
    {
        Directory.CreateDirectory(_dir);
        _store = new ModChangelogSeen(() => Path.Combine(_dir, ModChangelogSeen.FileName), () => 5000);
    }

    public void Dispose()
    {
        try { Directory.Delete(_dir, true); }
        catch (IOException) { }
    }

    private ModChangelogNotice Notice(TimeSpan? wait = null) => new(new ModChangelogSeams
    {
        Store = _store,
        Mods = () =>
        {
            _modsRead++;
            return _mods;
        },
        GlobalOn = () => _globalOn,
        ModsLoaded = () => _modsLoaded,
        Surface = new ModChangelogSurface(() => _known, () => _kind, () => _menuOpen, () => _openScreens, () => _off),
        Window = show => _window is { } make ? make(show) : NewWindow(show),
        AddTick = _ticks.Add,
        Work = a => a(),
        WaitForMods = wait ?? TimeSpan.FromSeconds(5),
        Log = (_, text) => _log.Add(text),
    });

    private FakeWindow NewWindow(IReadOnlyList<ModChangelogShow> show)
    {
        var w = new FakeWindow(show);
        _windows.Add(w);
        return w;
    }

    private static readonly ModChangelogEntry[] Log = [Make.Entry("1.4.0", "2026-12-07", "Fourth."), Make.Entry("1.2.0", null, "Second.")];

    private void Updated(params string[] ids)
    {
        _mods = ids.Select(id => Make.Mod(id, "1.4.0", Log)).ToArray();
        _store.EnsureLoaded();
        _store.Update(ids.Select(id => new ModChangelogChange(id, "1.1.0")));
    }

    private void Tick() => _ticks.Run!();

    [Fact]
    public async Task The_first_start_records_every_mod_silently_and_opens_nothing()
    {
        _mods = [Make.Mod("alpha", "1.4.0", Log), Make.Mod("beta", "0.3.0", [])];
        await Notice().Arm();
        Assert.Equal("1.4.0", _store.Records["alpha"].Seen);
        Assert.Equal("0.3.0", _store.Records["beta"].Seen);
        Assert.Equal(0, _ticks.Added);
        Assert.Empty(_windows);
    }

    [Fact]
    public async Task An_update_opens_one_window_at_the_main_menu_and_writes_nothing_while_it_is_open()
    {
        Updated("alpha");
        await Notice().Arm();
        Assert.Equal(1, _ticks.Added);
        Assert.Empty(_windows);  // nothing opens before a tick sees the main menu
        Tick();
        Tick();
        var w = Assert.Single(_windows);
        Assert.True(w.IsOpen);
        Assert.Equal(["alpha"], w.Show.Select(s => s.Id));
        Assert.Equal(["1.4.0", "1.2.0"], w.Show[0].Entries.Select(e => e.Version));
        Assert.Equal("1.1.0", _store.Records["alpha"].Seen);  // a quit now: it shows again at the next start
    }

    [Fact]
    public async Task Closing_the_window_marks_its_mods_read_with_the_check_boxes_and_it_never_comes_back()
    {
        Updated("alpha", "beta");
        await Notice().Arm();
        Tick();
        var w = Assert.Single(_windows);
        w.Boxes["beta"] = true;
        w.Close();
        Assert.Equal(new ModChangelogRecord("1.4.0", false, 5000), _store.Records["alpha"]);
        Assert.Equal(new ModChangelogRecord("1.4.0", true, 5000), _store.Records["beta"]);
        Assert.Equal(1, _ticks.Removed);
        Assert.True(w.Disposed);
        Tick();
        Tick();
        Assert.Single(_windows);
        Assert.False(w.IsOpen);
        Assert.Equal(1, w.Opens);
    }

    [Fact]
    public async Task Leaving_the_main_menu_closes_the_window_without_reading_it_and_it_opens_again_on_return()
    {
        Updated("alpha");
        await Notice().Arm();
        Tick();
        var w = Assert.Single(_windows);
        _kind = ScreenKind.Loading;
        Tick();
        Assert.False(w.IsOpen);
        Assert.Equal("1.1.0", _store.Records["alpha"].Seen);  // not acknowledged
        Assert.Equal(0, _ticks.Removed);
        Assert.False(w.Disposed);
        Tick();  // and it stays shut while the player is elsewhere
        Assert.False(w.IsOpen);
        _kind = ScreenKind.MainMenu;
        Tick();
        Assert.True(w.IsOpen);
        Assert.Equal(2, w.Opens);
        Assert.Single(_windows);
        w.Close();
        Assert.Equal("1.4.0", _store.Records["alpha"].Seen);
    }

    [Theory]
    [InlineData("menu")]
    [InlineData("screen")]
    [InlineData("off")]
    [InlineData("unknown")]
    [InlineData("title")]
    [InlineData("world")]
    public async Task Nothing_opens_until_the_main_menu_is_free(string blocker)
    {
        Updated("alpha");
        await Notice().Arm();
        switch (blocker)
        {
            case "menu": _menuOpen = true; break;
            case "screen": _openScreens = 1; break;
            case "off": _off = "no overlay on this build"; break;
            case "unknown": _known = false; break;
            case "title": _kind = ScreenKind.Title; break;
            default: _kind = ScreenKind.InGame; break;
        }
        Tick();
        Tick();
        Assert.Empty(_windows);
        (_menuOpen, _openScreens, _off, _known, _kind) = (false, 0, null, true, ScreenKind.MainMenu);
        Tick();
        Assert.True(Assert.Single(_windows).IsOpen);
    }

    [Fact]
    public async Task With_the_Kiln_setting_off_nothing_opens_and_the_mods_are_recorded_silently()
    {
        Updated("alpha");
        _globalOn = false;
        await Notice().Arm();
        Assert.Equal(0, _ticks.Added);
        Assert.Equal("1.4.0", _store.Records["alpha"].Seen);
        Assert.Empty(_windows);
    }

    [Fact]
    public async Task A_muted_mod_is_recorded_silently_and_the_others_still_show()
    {
        Updated("alpha", "beta");
        _store.Update([new ModChangelogChange("alpha", "1.1.0", true)]);
        await Notice().Arm();
        Tick();
        Assert.Equal(["beta"], Assert.Single(_windows).Show.Select(s => s.Id));
        Assert.Equal("1.4.0", _store.Records["alpha"].Seen);
        Assert.True(_store.Records["alpha"].Muted);
    }

    [Fact]
    public async Task The_Kiln_setting_turned_off_before_the_window_opens_keeps_it_shut_and_reads_the_mods_silently()
    {
        // read again when the window would open: the player may turn it off in the Kiln menu at the main menu meanwhile, and the
        // plan may have run before Kiln's config was read from its file (GameMenuEntries registers it at a later service tick)
        Updated("alpha");
        await Notice().Arm();
        _globalOn = false;
        Tick();
        Tick();
        Assert.Empty(_windows);
        Assert.Equal(new ModChangelogRecord("1.4.0", false, 5000), _store.Records["alpha"]);
        Assert.Equal(1, _ticks.Removed);
    }

    [Fact]
    public async Task A_mod_muted_on_the_Mods_page_before_the_window_opens_is_left_out_and_keeps_its_mute()
    {
        Updated("alpha", "beta");
        await Notice().Arm();
        await _store.SetMuted("alpha", true, "1.4.0");  // the Kiln menu open at the main menu, the mod's "Show after updates" off
        Tick();
        var w = Assert.Single(_windows);
        Assert.Equal(["beta"], w.Show.Select(s => s.Id));
        Assert.Equal(new ModChangelogRecord("1.4.0", true, 5000), _store.Records["alpha"]);
        w.Close();
        Assert.True(_store.Records["alpha"].Muted);
        Assert.Equal(new ModChangelogRecord("1.4.0", false, 5000), _store.Records["beta"]);
    }

    [Fact]
    public async Task With_every_mod_muted_before_the_window_opens_none_opens()
    {
        Updated("alpha");
        await Notice().Arm();
        await _store.SetMuted("alpha", true, "1.4.0");
        Tick();
        Tick();
        Assert.Empty(_windows);
        Assert.Equal(new ModChangelogRecord("1.4.0", true, 5000), _store.Records["alpha"]);
        Assert.Equal(1, _ticks.Removed);
    }

    [Fact]
    public async Task A_box_left_unticked_never_undoes_a_mute_made_while_the_window_was_open()
    {
        Updated("alpha");
        await Notice().Arm();
        Tick();
        var w = Assert.Single(_windows);
        await _store.SetMuted("alpha", true, "1.4.0");  // the Kiln menu over the window, its Mods page
        w.Close();
        Assert.Equal(new ModChangelogRecord("1.4.0", true, 5000), _store.Records["alpha"]);
    }

    [Fact]
    public async Task It_waits_for_the_mods_to_load_and_says_nothing_when_they_never_do()
    {
        Updated("alpha");
        _modsLoaded = false;
        var late = Notice(TimeSpan.FromMilliseconds(150));
        await late.Arm();
        Assert.Equal(0, _modsRead);
        Assert.Equal(0, _ticks.Added);
        Assert.Contains(_log, l => l.Contains("did not finish loading", StringComparison.Ordinal));
        _log.Clear();

        var slow = Notice(TimeSpan.FromSeconds(10));
        _ = Task.Run(async () =>
        {
            await Task.Delay(400);
            _modsLoaded = true;
        });
        await slow.Arm();
        Assert.Equal(1, _modsRead);
        Assert.Equal(1, _ticks.Added);
    }

    [Fact]
    public async Task It_is_armed_once_per_process()
    {
        Updated("alpha");
        var notice = Notice();
        await notice.Arm();
        await notice.Arm();
        Assert.Equal(1, _modsRead);
        Assert.Equal(1, _ticks.Added);
    }

    [Fact]
    public async Task A_window_that_cannot_be_made_is_logged_once_and_not_tried_again()
    {
        Updated("alpha");
        _window = _ => throw new InvalidOperationException("no overlay");
        await Notice().Arm();
        Tick();
        Tick();
        Assert.Single(_log, l => l.Contains("no overlay", StringComparison.Ordinal));
        Assert.Equal(1, _ticks.Removed);
        Assert.Equal("1.1.0", _store.Records["alpha"].Seen);  // never read: it shows at the next start
    }

    [Fact]
    public async Task A_mod_list_that_cannot_be_read_says_so_and_shows_nothing()
    {
        var notice = new ModChangelogNotice(new ModChangelogSeams
        {
            Store = _store,
            Mods = () => throw new IOException("locked"),
            Surface = new ModChangelogSurface(() => true, () => ScreenKind.MainMenu, () => false, () => 0, () => null),
            Window = NewWindow,
            AddTick = _ticks.Add,
            Work = a => a(),
            Log = (_, text) => _log.Add(text),
        });
        await notice.Arm();
        Assert.Equal(0, _ticks.Added);
        Assert.Contains(_log, l => l.Contains("locked", StringComparison.Ordinal));
    }

    [Fact]
    public void The_notice_arms_where_the_start_notice_does()
    {
        Assert.True(ModStartNotice.AtStart(screensKnown: true, ScreenKind.MainMenu));
        Assert.False(ModStartNotice.AtStart(screensKnown: true, ScreenKind.Title));
        Assert.True(ModStartNotice.Arrives(ScreenKind.Title, ScreenKind.MainMenu));
        Assert.False(ModStartNotice.Arrives(ScreenKind.MainMenu, ScreenKind.MainMenu));
    }
}

public sealed class ModChangelogCatalogTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), "kiln-changelog-catalog-" + Guid.NewGuid().ToString("N"));

    public ModChangelogCatalogTests() => Directory.CreateDirectory(Path.Combine(_root, "kiln", "state"));

    public void Dispose()
    {
        try { Directory.Delete(_root, true); }
        catch (IOException) { }
    }

    private static readonly ModChangelogEntry[] Log = [Make.Entry("1.4.0", "2026-12-07", "Fourth."), Make.Entry("1.3.0", null, "Third.")];

    private CatalogSnapshot Read(params KilnModInput[] kiln) => ModCatalog.Read(new CatalogSources
    {
        KilnRoot = Path.Combine(_root, "kiln"), Pid = 4242, ProcessStartUtc = DateTime.UtcNow.AddMinutes(-30), KilnMods = () => kiln, Side = "client",
    });

    [Fact]
    public void A_Kiln_row_carries_the_mods_notes_and_a_row_without_notes_carries_none()
    {
        var snap = Read(
            new KilnModInput("alpha", "Alpha", "1.4.0", Path.Combine(_root, "alpha"), ModSide.Both, ModState.Loaded, null, [], 0) { Changelog = Log },
            new KilnModInput("beta", "Beta", "0.1.0", Path.Combine(_root, "beta"), ModSide.Both, ModState.Loaded, null, [], 1));
        Assert.Equal(["1.4.0", "1.3.0"], snap.Mods.Single(m => m.Id == "alpha").Changelog.Select(e => e.Version));
        Assert.Empty(snap.Mods.Single(m => m.Id == "beta").Changelog);
    }
}

public sealed class ModChangelogDetailTests
{
    private static readonly ModChangelogEntry[] Log = [Make.Entry("1.4.0", "2026-12-07", "Fourth."), Make.Entry("1.3.0", null, "Third.")];

    private static ModDetail For(CatalogMod m, bool muted = false)
    {
        var facts = new PageModsTests.FakeFacts();
        var snap = PageModsTests.Fixture.Snap(m);
        var lib = new ModsLibrary();
        lib.Update(snap, facts);
        var row = lib.Rows.Single(r => r.Mod.Id == m.Id);
        return ModDetail.For(row, null, new ModDetailFacts("client", snap, [], false, null, false, muted));
    }

    [Fact]
    public void The_detail_of_a_Kiln_mod_carries_its_notes_and_whether_they_are_muted()
    {
        var m = PageModsTests.Fixture.Mod("kiln", "alpha", "Alpha", version: "1.4.0") with { Changelog = Log };
        var d = For(m);
        Assert.Equal(["1.4.0", "1.3.0"], d.Changelog.Select(e => e.Version));
        Assert.False(d.ChangelogMuted);
        Assert.True(For(m, muted: true).ChangelogMuted);
    }

    [Theory]
    [InlineData("native")]
    [InlineData("eml")]
    [InlineData("shroudforge")]
    public void No_other_engine_shows_notes(string engine)
    {
        var m = PageModsTests.Fixture.Mod(engine, "alpha", "Alpha") with { Changelog = Log };
        Assert.Empty(For(m).Changelog);
    }
}

public sealed class ModChangelogWordsTests
{
    [Theory]
    [InlineData("Fixed the clock.", "Fixed the clock.")]
    [InlineData("- Fixed the clock.", "Fixed the clock.")]
    [InlineData("* Fixed the clock.", "Fixed the clock.")]
    [InlineData("• Fixed the clock.", "Fixed the clock.")]
    [InlineData("- - nested", "- nested")]                       // one mark only
    [InlineData("-1 to the cost", "-1 to the cost")]               // not a mark: no space after it
    [InlineData("**Bold** and # not a heading", "**Bold** and # not a heading")]  // no markup is read
    [InlineData("- ", "- ")]                                       // nothing but the mark: as typed
    [InlineData("- first line\nsecond line", "first line\nsecond line")]
    [InlineData("first line\r\nsecond line\rthird", "first line\nsecond line\nthird")]  // a Windows line break is one line break
    public void A_notes_leading_mark_is_left_off_when_drawn_and_nothing_else_is_read_as_markup(string note, string drawn) =>
        Assert.Equal(drawn, ModChangelogScreen.BulletText(note));

    [Fact]
    public void An_entrys_caption_is_the_version_and_the_day_when_it_has_one()
    {
        Assert.Equal("1.4.0 · 2026-12-07", ModChangelogScreen.Caption(Make.Entry("1.4.0", "2026-12-07")));
        Assert.Equal("1.4.0", ModChangelogScreen.Caption(Make.Entry("1.4.0")));
        Assert.Equal("1.0.0-rc.1", ModChangelogScreen.Caption(Make.Entry("1.0.0-rc.1")));  // never changed to capitals
    }

    [Fact]
    public void An_entry_is_made_ready_to_draw_once()
    {
        var e = Make.Entry("1.4.0", "2026-12-07", "- Fixed the clock.", "Saved\r\nper world.");
        var drawn = ModChangelogScreen.Drawn(e);
        Assert.Same(drawn, ModChangelogScreen.Drawn(e));  // the window and the Mods page draw every frame: nothing is made again
        Assert.Equal("1.4.0 · 2026-12-07", drawn.Caption);
        Assert.Equal(["Fixed the clock.", "Saved\nper world."], drawn.Bullets);
    }

    [Fact]
    public void The_windows_kit_keeps_every_paragraph_one_frame_wraps()
    {
        // each mod: its name, "from → to", the older versions' line and one paragraph a note; the foot's line; twice over
        var full = Enumerable.Range(0, 3).Select(m => new ModChangelogShow("m" + m, "M", "1.0.0", "2.0.0",
            [.. Enumerable.Range(0, ModChangelogPlan.MaxEntriesPerMod).Select(v => Make.Entry("1." + v + ".0", null, [.. Enumerable.Range(0, 30).Select(n => "Note " + n)]))], 4)).ToArray();
        Assert.Equal(2 * (1 + 3 * (3 + 10 * 30)), ModChangelogScreen.WrapsFor(full));
        Assert.Equal(512, ModChangelogScreen.WrapsFor([new ModChangelogShow("m", "M", "1.0.0", "1.1.0", [Make.Entry("1.1.0")], 0)]));
    }

    [Fact]
    public void The_Kiln_setting_is_on_by_default_and_before_its_config_is_registered()
    {
        Assert.True(new MenuSettings().ModChangelogs);
        Assert.True(GameMenuEntries.ChangelogsShown);
    }

    [Theory]
    [InlineData("de")]
    [InlineData("en")]
    [InlineData("es")]
    [InlineData("fr")]
    [InlineData("it")]
    [InlineData("ja")]
    [InlineData("ko")]
    [InlineData("pl")]
    [InlineData("pt-BR")]
    [InlineData("ru")]
    [InlineData("zh-CN")]
    public void Every_language_has_the_windows_words_in_its_plural_forms(string language)
    {
        var dir = Root();
        var table = ModLocale.ParseText(File.ReadAllText(Path.Combine(dir, "runtime", "locales", language + ".json")), _ => { });
        foreach (var key in new[] { "changelog.title", "changelog.from_to", "changelog.mute", "changelog.close", "changelog.where",
                     "modspage.detail.whatsnew", "modspage.detail.whatsnew_all", "modspage.detail.whatsnew_less", "modspage.detail.whatsnew_after" })
            Assert.True(table.ContainsKey(key), language + " lacks " + key);
        foreach (var group in new[] { "changelog.count", "changelog.more_older" })
        {
            Assert.True(table.ContainsKey(group + ".other"), language + " lacks " + group + ".other");
            // every form the language has has the count in it, so "1 mod" and "5 mods" are told apart where they differ
            foreach (var form in new[] { "one", "few", "many" })
                if (table.TryGetValue(group + "." + form, out var text)) Assert.Contains("{count}", text);
        }
        if (language is "ru" or "pl")
            foreach (var group in new[] { "changelog.count", "changelog.more_older" })
                foreach (var form in new[] { "one", "few", "many", "other" })
                    Assert.True(table.ContainsKey(group + "." + form), language + " lacks " + group + "." + form);
    }

    private static string Root([System.Runtime.CompilerServices.CallerFilePath] string source = "")
    {
        var d = Path.GetDirectoryName(source);
        while (d is not null && !File.Exists(Path.Combine(d, "VERSION"))) d = Path.GetDirectoryName(d);
        return d ?? throw new InvalidOperationException("no repository above " + source);
    }
}
