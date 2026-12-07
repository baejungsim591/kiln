// SPDX-License-Identifier: MIT
// CropStageEvent: posted in the step after a planted crop's stage appears (planted, grown, or made again after a load), only
// while a handler subscribes. With none, a step reads nothing and keeps nothing; a wild plant and the flame altar's model never
// raise it; a crop whose root names a stage that is not there yet is looked at again in the next step.
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace QueriesTests;

[Collection("crops")]
public sealed class CropEventTests : IDisposable
{
    private readonly FakeCrops _game = new();
    private readonly List<EventSubscription> _subs = [];
    private static EntityId E(uint id) => FakeCrops.E(id);

    public CropEventTests()
    {
        CropReads.Reset();
        CropWatch.Reset();
        CropReads.World = _game;
    }

    public void Dispose()
    {
        foreach (var s in _subs) s.Dispose();
        CropWatch.Reset();
        CropReads.Reset();
    }

    private KilnHarness Started()
    {
        var kiln = new KilnHarness();
        CropWatch.Start();
        kiln.Step(2);
        return kiln;
    }

    private List<CropStageEvent> Watch(KilnHarness kiln, EventFilter? filter = null)
    {
        var seen = new List<CropStageEvent>();
        _subs.Add(kiln.Run(() => filter is null ? Events.On<CropStageEvent>(seen.Add) : Events.On<CropStageEvent>(seen.Add, filter)));
        return seen;
    }

    private void Counted(Action<int> check) => check(_game.RootsCalls + _game.ReadCalls + _game.GrowthCalls + _game.ExistsCalls);

    // ---- demand ----

    [Fact]
    public void With_no_handler_a_step_reads_nothing_and_keeps_nothing()
    {
        _game.Crop(10, stage: 11, level: 3);
        _game.Crop(12, stage: 13, level: 1);
        using var kiln = Started();
        kiln.Step(5);
        Counted(n => Assert.Equal(0, n));
        Assert.Equal(0, CropWatch.Followed);
    }

    [Fact]
    public void A_handler_that_leaves_stops_the_reading_again()
    {
        _game.Crop(10, stage: 11, level: 3);
        using var kiln = Started();
        var sub = kiln.Run(() => Events.On<CropStageEvent>(_ => { }));
        kiln.Step(2);
        Assert.True(_game.RootsCalls >= 1 && _game.ReadCalls >= 2);
        Assert.Equal(1, CropWatch.Followed);
        sub.Dispose();
        var (roots, reads, growth, exists) = (_game.RootsCalls, _game.ReadCalls, _game.GrowthCalls, _game.ExistsCalls);
        kiln.Step(4);
        Assert.Equal((roots, reads, growth, exists), (_game.RootsCalls, _game.ReadCalls, _game.GrowthCalls, _game.ExistsCalls));
        Assert.Equal(0, CropWatch.Followed);
    }

    [Fact]
    public void Subscribing_throws_by_the_rows_name_while_crops_are_off()
    {
        _game.Off = new CropsOff(CapabilityReason.SymbolMissing, "no DynamicUpgrade on this build");
        using var kiln = Started();
        var e = Assert.Throws<KilnUnavailableException>(() => kiln.Run(() => Events.On<CropStageEvent>(_ => { })));
        Assert.Equal("queries.crops", e.Capability);
        Assert.False(kiln.Run(() => Events.HasSubscribers<CropStageEvent>()));
    }

    [Fact]
    public void Subscribing_throws_when_the_game_turns_it_off_after_the_row_was_reported_on()
    {
        using var kiln = Started();
        _subs.Add(kiln.Run(() => Events.On<CropStageEvent>(_ => { })));  // on now
        _game.Off = new CropsOff(CapabilityReason.WrongSide, KilnCropWorld.JoinedText);
        var e = Assert.Throws<KilnUnavailableException>(() => kiln.Run(() => Events.On<CropStageEvent>(_ => { })));
        Assert.Equal("queries.crops", e.Capability);
        Assert.Contains("joined", e.Message);
    }

    [Fact]
    public void A_world_that_goes_away_under_a_handler_is_not_watched_and_does_not_throw()
    {
        _game.Crop(10, stage: 11, level: 3);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step();
        Assert.Single(seen);
        _game.Off = new CropsOff(CapabilityReason.WrongSide, KilnCropWorld.JoinedText);
        var roots = _game.RootsCalls;
        kiln.Step(3);
        Assert.Equal(roots, _game.RootsCalls);
        Assert.Equal(0, CropWatch.Followed);
        _game.Off = null;  // it is back: every live crop is reported once again
        kiln.Step();
        Assert.Equal(2, seen.Count);
        Assert.Equal(CropStageCause.Appeared, seen[1].Cause);
    }

    // ---- what is posted ----

    [Fact]
    public void Every_planted_crop_is_reported_once_when_the_first_handler_subscribes()
    {
        _game.Crop(10, stage: 11, level: 3, levels: [1, 2, 3, 4]);
        _game.Crop(12, stage: 13, level: 4, levels: [1, 2, 3, 4]);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(4);
        Assert.Equal([E(10), E(12)], seen.Select(e => e.Crop).OrderBy(c => c.Value));
        Assert.All(seen, e => Assert.Equal(CropStageCause.Appeared, e.Cause));
        var first = seen.Single(e => e.Crop == E(10));
        Assert.Equal((E(11), 3, 2, 4, false), (first.Stage, first.StageLevel, first.StageIndex, first.StageCount, first.IsLastStage));
        Assert.True(seen.Single(e => e.Crop == E(12)).IsLastStage);
        Assert.Equal(CropPart.Stage, first.Info.Part);
        Assert.False(string.IsNullOrWhiteSpace(first.DisplayName));
        Assert.NotNull(first.ToString());
    }

    [Fact]
    public void A_crop_that_grows_posts_its_next_stage_and_only_once()
    {
        _game.Crop(10, stage: 11, level: 1, levels: [1, 2, 3]);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(3);
        Assert.Single(seen);
        _game.Name(10, 14, 2);
        kiln.Step(3);
        Assert.Equal(2, seen.Count);
        var grew = seen[1];
        Assert.Equal((E(10), E(14), 2, CropStageCause.Grew), (grew.Crop, grew.Stage, grew.StageLevel, grew.Cause));
        Assert.Equal((1, 3, false), (grew.StageIndex, grew.StageCount, grew.IsLastStage));
    }

    [Theory]
    [InlineData(2, 2)]  // made again at the same level: its area was loaded again
    [InlineData(2, 1)]  // set back to an earlier level
    public void A_stage_made_again_at_the_same_or_a_lower_level_posts_respawned_with_the_new_id(int before, int after)
    {
        _game.Crop(10, stage: 11, level: before);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(2);
        _game.Alive.Remove(E(11));
        _game.Name(10, 20, after);  // a new entity, as after a load
        kiln.Step(2);
        Assert.Equal(2, seen.Count);
        Assert.Equal((E(20), after, CropStageCause.Respawned), (seen[1].Stage, seen[1].StageLevel, seen[1].Cause));
        Assert.Equal(E(10), seen[1].Crop);  // the root keeps its id
    }

    [Fact]
    public void A_root_that_names_a_stage_not_there_yet_posts_when_it_is()
    {
        _game.Crop(10);  // just loaded: the game has not spawned the stage
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(3);
        Assert.Empty(seen);
        _game.Upgrades[E(10)] = new CropRoot(E(20), 2);  // named, not spawned
        kiln.Step(3);
        Assert.Empty(seen);
        _game.Alive.Add(E(20));
        _game.Links[E(20)] = [E(10)];
        kiln.Step();
        var e = Assert.Single(seen);
        Assert.Equal((E(10), E(20), 2, CropStageCause.Appeared), (e.Crop, e.Stage, e.StageLevel, e.Cause));
    }

    [Fact]
    public void Two_changes_inside_one_step_post_one_event_for_the_stage_that_is_there()
    {
        _game.Crop(10, stage: 11, level: 1);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(2);
        _game.Name(10, 12, 2);
        _game.Name(10, 13, 3);
        kiln.Step(2);
        Assert.Equal(2, seen.Count);
        Assert.Equal((E(13), 3), (seen[1].Stage, seen[1].StageLevel));
    }

    [Fact]
    public void A_crop_that_is_gone_and_planted_again_under_the_same_id_is_new()
    {
        _game.Crop(10, stage: 11, level: 3);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(2);
        Assert.Single(seen);
        _game.Order.Remove(E(10));  // gone
        kiln.Step(CropWatch.PassEvery + 1);
        Assert.Equal(0, CropWatch.Followed);
        _game.Order.Add(E(10));
        kiln.Step(CropWatch.PassEvery + 1);
        Assert.Equal(2, seen.Count);
        Assert.Equal(CropStageCause.Appeared, seen[1].Cause);
    }

    [Fact]
    public void A_new_server_world_reports_its_crops_anew_even_under_ids_seen_in_the_last_one()
    {
        _game.Crop(10, stage: 11, level: 3);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(2);
        Assert.Single(seen);
        // a game that hosts leaves its world and loads it again without a restart: the root and its stage come back under the
        // ids the last world gave them, and a mod still learns of the crop in the new world
        kiln.LeaveWorld();
        kiln.Step(2);
        kiln.EnterWorld();
        kiln.Step(2);
        Assert.Equal(2, seen.Count);
        Assert.Equal((E(10), E(11), CropStageCause.Appeared), (seen[1].Crop, seen[1].Stage, seen[1].Cause));
        kiln.Step(CropWatch.PassEvery + 1);
        Assert.Equal(2, seen.Count);  // once per world, not once per step
    }

    [Fact]
    public void A_wild_plant_the_flame_altar_and_a_root_that_cannot_be_read_post_nothing()
    {
        _game.Wild(20);
        _game.Altar(30, 31);
        _game.Broken(40);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(5);
        Assert.Empty(seen);
    }

    // ---- cost ----

    [Fact]
    public void The_world_is_walked_every_few_steps_and_a_followed_crop_is_read_every_step()
    {
        _game.Crop(10, stage: 11, level: 1);
        using var kiln = Started();
        Watch(kiln);
        kiln.Step(1);
        Assert.Equal(1, _game.RootsCalls);  // the first step with a handler walks it
        var (roots, reads) = (_game.RootsCalls, _game.ReadCalls);
        var steps = 3 * CropWatch.PassEvery;
        kiln.Step(steps);
        Assert.InRange(_game.RootsCalls - roots, 2, 4);  // about one pass in every PassEvery steps, not one in every step
        Assert.True(_game.ReadCalls - reads >= steps, "the one followed crop is read in every step");
    }

    [Fact]
    public void A_crop_that_grows_between_two_passes_is_seen_in_the_next_step()
    {
        _game.Crop(10, stage: 11, level: 1);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(2);
        var roots = _game.RootsCalls;
        _game.Name(10, 12, 2);
        kiln.Step(1);
        Assert.Equal(2, seen.Count);
        Assert.Equal(roots, _game.RootsCalls);  // no pass was needed
    }

    [Fact]
    public void A_crop_planted_between_two_passes_is_found_by_the_next_pass()
    {
        _game.Crop(10, stage: 11, level: 1);
        using var kiln = Started();
        var seen = Watch(kiln);
        kiln.Step(3);
        _game.Crop(20, stage: 21, level: 1);
        kiln.Step(CropWatch.PassEvery);
        Assert.Equal([E(10), E(20)], seen.Select(e => e.Crop).OrderBy(c => c.Value));
        Assert.All(seen, e => Assert.Equal(CropStageCause.Appeared, e.Cause));
    }

    // ---- handlers ----

    [Fact]
    public void A_handler_can_watch_one_crop_by_its_root_or_its_stage()
    {
        _game.Crop(10, stage: 11, level: 1);
        _game.Crop(12, stage: 13, level: 1);
        using var kiln = Started();
        var byRoot = Watch(kiln, EventFilter.ForEntity(E(10)));
        var byStage = Watch(kiln, EventFilter.ForEntity(E(13)));
        kiln.Step(2);
        Assert.Equal([E(10)], byRoot.Select(e => e.Crop));
        Assert.Equal([E(12)], byStage.Select(e => e.Crop));
    }

    [Fact]
    public void The_event_is_posted_on_the_tick_thread_and_can_be_made_for_a_handler_test()
    {
        var stage = new CropResult(E(11), CropPart.Stage, null) { Crop = E(10), Stage = E(11), StageLevel = 2, StageIndex = 1, StageCount = 4 };
        var made = new CropStageEvent(stage, CropStageCause.Grew);
        Assert.Equal((E(10), E(11), 2, 1, 4), (made.Crop, made.Stage, made.StageLevel, made.StageIndex, made.StageCount));
        Assert.True(made.Involves(E(10)));
        Assert.True(made.Involves(E(11)));
        Assert.False(made.Involves(E(12)));
        Assert.False(made.Involves(EntityId.None));
        Assert.Throws<ArgumentNullException>(() => new CropStageEvent(null!, CropStageCause.Grew));
        Assert.Throws<ArgumentException>(() => new CropStageEvent(new CropResult(E(10), CropPart.Crop, null), CropStageCause.Grew));
        Assert.Throws<ArgumentException>(() => new CropStageEvent(new CropResult(E(10), CropPart.None, null), CropStageCause.Grew));
    }

    [Fact]
    public void A_handler_that_throws_does_not_stop_the_watch()
    {
        _game.Crop(10, stage: 11, level: 1);
        using var kiln = Started();
        var calls = 0;
        _subs.Add(kiln.Run(() => Events.On<CropStageEvent>(_ =>
        {
            calls++;
            throw new InvalidOperationException("a mod's bug");
        })));
        kiln.Step(2);
        _game.Name(10, 12, 2);
        kiln.Step(2);
        Assert.Equal(2, calls);
    }
}
