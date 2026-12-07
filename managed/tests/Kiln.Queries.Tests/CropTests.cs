// SPDX-License-Identifier: MIT
// Crops (Crops.Of, Crops.IsPlanted, Crops.All): a planted crop's stage and root are told from a wild plant of the same template
// by the links the game gives them, on a fake game (ICropWorld) under the test kit's tick thread and capability rows. A stage
// that Kiln cannot read is Unknown, never "wild"; a row that is off throws by its name; the per-step index is built once.
using Kiln;
using Kiln.TestKit;
using Xunit;

namespace QueriesTests;

// the crop answers and the watch are process-wide (CropReads, CropWatch): the two crop classes run one after the other
[Collection("crops")]
public sealed class CropTests : IDisposable
{
    private readonly FakeCrops _game = new();
    private static EntityId E(uint id) => FakeCrops.E(id);

    public CropTests()
    {
        CropReads.Reset();
        CropReads.World = _game;
    }

    public void Dispose() => CropReads.Reset();

    private static KilnHarness Started()
    {
        var kiln = new KilnHarness();
        kiln.Step(2);
        return kiln;
    }

    // ---- a stage ----

    [Fact]
    public void A_planted_crops_stage_links_back_to_its_root_and_the_root_names_it()
    {
        _game.Crop(10, stage: 11, level: 3);
        using var kiln = Started();
        var r = kiln.Run(() => Crops.Of(E(11)));
        Assert.Equal((E(11), CropPart.Stage, null, true, true), (r.Entity, r.Part, r.Reason, r.Ok, r.IsPlanted));
        Assert.Equal((E(10), E(11), 3), (r.Crop, r.Stage, r.StageLevel));
        Assert.Equal(true, kiln.Run(() => Crops.IsPlanted(E(11))));
        Assert.NotNull(r.CropTemplate);
        Assert.NotNull(r.StageTemplate);
        Assert.Contains("Test Plant", r.DisplayName);
        Assert.Equal(0, _game.RootsCalls);  // the links decided: no pass over the world
    }

    [Fact]
    public void A_wild_plant_of_the_same_template_has_no_root_and_is_none()
    {
        _game.Crop(10, stage: 11, level: 3);
        var wild = _game.Wild(20);
        using var kiln = Started();
        var r = kiln.Run(() => Crops.Of(wild));
        Assert.Equal((CropPart.None, null, true, false), (r.Part, r.Reason, r.Ok, r.IsPlanted));
        Assert.Equal((EntityId.None, EntityId.None, 0, -1, 0), (r.Crop, r.Stage, r.StageLevel, r.StageIndex, r.StageCount));
        Assert.False(r.IsLastStage);
        Assert.Equal(false, kiln.Run(() => Crops.IsPlanted(wild)));
    }

    [Fact]
    public void A_back_link_to_a_root_without_growth_is_none_a_flame_altars_model()
    {
        var model = _game.Altar(30, 31);
        using var kiln = Started();
        var r = kiln.Run(() => Crops.Of(model));
        Assert.Equal(CropPart.None, r.Part);
        Assert.Equal(false, kiln.Run(() => Crops.IsPlanted(model)));
        // the altar's root is no crop either
        Assert.Equal(CropPart.None, kiln.Run(() => Crops.Of(E(30))).Part);
        Assert.Empty(kiln.Run(() => Crops.All()));
    }

    [Fact]
    public void A_stale_back_link_to_a_root_that_names_another_stage_is_none()
    {
        _game.Crop(10, stage: 11, level: 2);
        var old = _game.Wild(12);
        _game.Links[old] = [E(10)];  // the root grew past it: 11 is its stage now, 12 is what is left
        using var kiln = Started();
        Assert.Equal(CropPart.None, kiln.Run(() => Crops.Of(old)).Part);
        Assert.Equal(CropPart.Stage, kiln.Run(() => Crops.Of(E(11))).Part);
    }

    [Fact]
    public void Every_back_link_is_tried_not_only_the_first()
    {
        _game.Crop(10, stage: 11, level: 1);
        _game.Altar(30, 31);
        _game.Links[E(11)] = [E(31), E(30), E(10)];  // an altar, a root that names someone else, the crop's root
        using var kiln = Started();
        Assert.Equal((CropPart.Stage, E(10)), (kiln.Run(() => Crops.Of(E(11))).Part, kiln.Run(() => Crops.Of(E(11))).Crop));
    }

    [Fact]
    public void Without_back_links_the_roots_name_their_stages_through_one_index_per_step()
    {
        _game.Crop(10, stage: 11, level: 3, back: false);
        _game.Crop(12, stage: 13, level: 1, back: false);
        _game.Wild(20);
        _game.Wild(21);
        using var kiln = Started();
        var results = kiln.Run(() => new[] { E(11), E(13), E(20), E(21), E(11) }.Select(e => Crops.Of(e).Part).ToArray());
        Assert.Equal([CropPart.Stage, CropPart.Stage, CropPart.None, CropPart.None, CropPart.Stage], results);
        Assert.Equal(1, _game.RootsCalls);  // five asks, one pass
        Assert.Equal(E(12), kiln.Run(() => Crops.Of(E(13))).Crop);
        Assert.Equal(1, _game.RootsCalls);
        _game.Step++;  // the next step: the roots may have changed
        kiln.Run(() => Crops.Of(E(20)));
        kiln.Run(() => Crops.Of(E(21)));
        Assert.Equal(2, _game.RootsCalls);
        _game.WorldStep++;  // the world's own step moved inside one service step
        kiln.Run(() => Crops.Of(E(20)));
        Assert.Equal(3, _game.RootsCalls);
    }

    [Fact]
    public void An_index_that_names_a_stage_the_root_no_longer_names_is_not_believed()
    {
        _game.Crop(10, stage: 11, level: 3, back: false);
        using var kiln = Started();
        Assert.Equal(CropPart.Stage, kiln.Run(() => Crops.Of(E(11))).Part);
        _game.Name(10, 14, 4, back: false);  // a mod or the game moved the root on, inside the same step
        Assert.Equal(CropPart.None, kiln.Run(() => Crops.Of(E(11))).Part);
    }

    [Fact]
    public void Many_asks_in_one_step_cost_one_pass_over_the_world()
    {
        _game.Crop(10, stage: 11, level: 3);
        for (uint i = 100; i < 600; i++) _game.Wild(i);
        using var kiln = Started();
        var parts = kiln.Run(() => Enumerable.Range(100, 500).Select(i => Crops.Of(E((uint)i)).Part).Distinct().ToArray());
        Assert.Equal([CropPart.None], parts);
        Assert.Equal(1, _game.RootsCalls);
    }

    // ---- a root ----

    [Fact]
    public void A_growth_root_asked_about_itself_is_the_crop_with_its_current_stage()
    {
        _game.Crop(10, stage: 11, level: 3);
        using var kiln = Started();
        var r = kiln.Run(() => Crops.Of(E(10)));
        Assert.Equal((E(10), CropPart.Crop, true), (r.Entity, r.Part, r.IsPlanted));
        Assert.Equal((E(10), E(11), 3), (r.Crop, r.Stage, r.StageLevel));
        Assert.NotNull(r.CropTemplate);
        Assert.NotNull(r.StageTemplate);
        Assert.Equal(true, kiln.Run(() => Crops.IsPlanted(E(10))));
    }

    [Fact]
    public void A_root_with_no_stage_or_a_stage_that_is_gone_is_still_the_crop()
    {
        _game.Crop(10);                 // just loaded: the game has not spawned its stage yet
        _game.Crop(12, stage: 13, level: 2);
        _game.Alive.Remove(E(13));      // its stage is gone for a moment
        using var kiln = Started();
        foreach (var root in new[] { E(10), E(12) })
        {
            var r = kiln.Run(() => Crops.Of(root));
            Assert.Equal((CropPart.Crop, root, EntityId.None, 0, null), (r.Part, r.Crop, r.Stage, r.StageLevel, r.StageTemplate));
            Assert.Equal((-1, 0), (r.StageIndex, r.StageCount));
        }
    }

    // ---- not known ----

    [Fact]
    public void An_entity_that_is_gone_is_unknown_never_wild()
    {
        using var kiln = Started();
        foreach (var gone in new[] { E(99), EntityId.None })
        {
            var r = kiln.Run(() => Crops.Of(gone));
            Assert.Equal((CropPart.Unknown, "EntityGone", false, false), (r.Part, r.Reason, r.Ok, r.IsPlanted));
            Assert.Null(kiln.Run(() => Crops.IsPlanted(gone)));
            Assert.False(string.IsNullOrWhiteSpace(r.DisplayName));
        }
    }

    [Fact]
    public void A_root_whose_bytes_cannot_be_read_is_unknown_never_none()
    {
        _game.Broken(10);
        var wild = _game.Wild(20);
        using var kiln = Started();
        var root = kiln.Run(() => Crops.Of(E(10)));
        Assert.Equal((CropPart.Unknown, "Unreadable", false), (root.Part, root.Reason, root.Ok));
        Assert.Null(kiln.Run(() => Crops.IsPlanted(E(10))));
        // a stage that links to it, and an entity the index cannot rule out while a root is unreadable
        _game.Links[wild] = [E(10)];
        Assert.Equal("Unreadable", kiln.Run(() => Crops.Of(wild)).Reason);
        _game.Links.Remove(wild);
        Assert.Equal((CropPart.Unknown, "Unreadable"), (kiln.Run(() => Crops.Of(wild)).Part, kiln.Run(() => Crops.Of(wild)).Reason));
        Assert.Null(kiln.Run(() => Crops.IsPlanted(wild)));
    }

    // ---- the row ----

    [Theory]
    [InlineData(CapabilityReason.WrongSide)]
    [InlineData(CapabilityReason.SymbolMissing)]
    [InlineData(CapabilityReason.ServiceOlder)]
    public void A_row_that_is_off_throws_by_its_name_for_every_member(CapabilityReason reason)
    {
        _game.Crop(10, stage: 11, level: 1);
        using var kiln = Started();
        Assert.True(kiln.Run(() => Crops.Of(E(11))).Ok);
        _game.Off = new CropsOff(reason, "the row is off in this test");
        Assert.Equal("queries.crops", Assert.Throws<KilnUnavailableException>(() => kiln.Run(() => Crops.Of(E(11)))).Capability);
        Assert.Equal("queries.crops", Assert.Throws<KilnUnavailableException>(() => kiln.Run(() => Crops.IsPlanted(E(11)))).Capability);
        Assert.Equal("queries.crops", Assert.Throws<KilnUnavailableException>(() => kiln.Run(() => Crops.All())).Capability);
        Assert.Equal(reason, kiln.Run(() => Capabilities.Get(Crops.Capability)).Reason);
        _game.Off = null;
        Assert.True(kiln.Run(() => Crops.Of(E(11))).Ok);
        Assert.Equal(CapabilityState.Available, kiln.Run(() => Capabilities.Get(Crops.Capability)).State);
    }

    [Fact]
    public void Crops_belong_to_the_tick_thread()
    {
        using var kiln = Started();
        Assert.Throws<InvalidOperationException>(() => Crops.Of(E(11)));
        Assert.Throws<InvalidOperationException>(() => Crops.IsPlanted(E(11)));
        Assert.Throws<InvalidOperationException>(() => Crops.All());
    }

    // ---- names ----

    [Fact]
    public void Every_answer_has_a_display_name_that_is_never_empty()
    {
        _game.Crop(10, stage: 11, level: 3);
        var wild = _game.Wild(20);
        using var kiln = Started();
        foreach (var e in new[] { E(10), E(11), wild, E(99), EntityId.None })
        {
            var r = kiln.Run(() => Crops.Of(e));
            Assert.False(string.IsNullOrWhiteSpace(r.DisplayName), $"{e}: {r.Part}");
            Assert.False(string.IsNullOrWhiteSpace(r.ToString()));
        }
        Assert.Equal(DisplayNameSource.Derived, kiln.Run(() => Crops.Of(E(11))).DisplayNameSource);
        Assert.False(string.IsNullOrWhiteSpace(new CropResult(E(1), CropPart.None, null).DisplayName));
    }

    // ---- stage order ----

    [Theory]
    [InlineData(1, 0, false)]
    [InlineData(3, 2, false)]
    [InlineData(6, 5, true)]
    public void The_stage_knows_its_place_among_the_crops_stages(int level, int index, bool last)
    {
        _game.Crop(10, stage: 11, level: level, levels: [1, 2, 3, 4, 5, 6]);
        using var kiln = Started();
        var stage = kiln.Run(() => Crops.Of(E(11)));
        Assert.Equal((index, 6, last), (stage.StageIndex, stage.StageCount, stage.IsLastStage));
        var crop = kiln.Run(() => Crops.Of(E(10)));
        Assert.Equal((index, 6, last), (crop.StageIndex, crop.StageCount, crop.IsLastStage));
    }

    [Fact]
    public void Without_the_games_resources_the_order_is_unknown_not_a_failure()
    {
        _game.Crop(10, stage: 11, level: 6);  // the fake has no levels for the root
        using var kiln = Started();
        var r = kiln.Run(() => Crops.Of(E(11)));
        Assert.Equal((CropPart.Stage, -1, 0, false), (r.Part, r.StageIndex, r.StageCount, r.IsLastStage));
        _game.StageLevels[E(10)] = [1, 2, 3];  // a level the template does not list
        var odd = kiln.Run(() => Crops.Of(E(11)));
        Assert.Equal((-1, 3, false), (odd.StageIndex, odd.StageCount, odd.IsLastStage));
    }

    // ---- All ----

    [Fact]
    public void All_lists_every_planted_crop_nearest_first_with_its_stage()
    {
        _game.Crop(10, stage: 11, level: 3, at: new WorldPosition(30, 0, 0));
        _game.Crop(12, stage: 13, level: 1, at: new WorldPosition(10, 0, 0));
        _game.Crop(14, at: new WorldPosition(20, 0, 0));
        _game.Wild(20);
        _game.Altar(30, 31);
        using var kiln = Started();
        var near = kiln.Run(() => Crops.All(new WorldPosition(0, 0, 0)));
        Assert.Equal([E(12), E(14), E(10)], near.Select(c => c.Entity));
        Assert.All(near, c => Assert.Equal(CropPart.Crop, c.Part));
        Assert.Equal([E(13), EntityId.None, E(11)], near.Select(c => c.Stage));
        Assert.Equal([E(12), E(14)], kiln.Run(() => Crops.All(new WorldPosition(0, 0, 0), 25)).Select(c => c.Entity));
        Assert.Equal([E(10), E(12), E(14)], kiln.Run(() => Crops.All()).Select(c => c.Entity));  // no point: by id
        Assert.Equal(1, _game.RootsCalls);  // one index for the step
    }

    [Fact]
    public void All_with_a_point_leaves_out_a_crop_with_no_position_and_one_it_cannot_read()
    {
        _game.Crop(10, stage: 11, level: 3, at: new WorldPosition(5, 0, 0));
        _game.Crop(12, stage: 13, level: 1);
        _game.Broken(14);
        using var kiln = Started();
        Assert.Equal([E(10)], kiln.Run(() => Crops.All(new WorldPosition(0, 0, 0))).Select(c => c.Entity));
        Assert.Equal([E(10), E(12)], kiln.Run(() => Crops.All()).Select(c => c.Entity));
    }

    [Theory]
    [InlineData(-1.0)]
    [InlineData(double.NaN)]
    [InlineData(double.PositiveInfinity)]
    public void All_refuses_a_radius_that_is_not_a_distance(double radius)
    {
        using var kiln = Started();
        Assert.Throws<ArgumentException>(() => kiln.Run(() => Crops.All(new WorldPosition(0, 0, 0), radius)));
        Assert.Throws<ArgumentException>(() => kiln.Run(() => Crops.All(new WorldPosition(double.NaN, 0, 0))));
    }
}
