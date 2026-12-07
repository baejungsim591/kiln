// SPDX-License-Identifier: MIT
// Crops lab test (kiln#199), on a dedicated server with no player. Prints "crops-test: PASS" / "FAIL" / "INFO" lines to
// kiln.log. Two phases, told apart by a state file in the mod's data folder:
//   A (first start): the rows and the game's types, a soil patch on the lab world's flat plateau, a growth root
//      (T1_Plant_Growth_Cattails) planted on it, its stage with the raw links the game gave it, a wild plant of the same
//      template (Crops says None), every CropStageEvent, the world's own wild plants (None); then it writes the state file.
//   B (after a stop and a start of the same lab): the root and its new stage, the old stage gone, Crops.Of says Stage again.
// Each phase ends with "crops-test: DONE phase=<A|B> pass=<n> fail=<n>". The optional file crops-test.json in the data folder
// ({"soil": 12, "template": "T1_Plant_Growth_Cattails"}) picks the soil material (low byte of a voxel) and the root's template.
using System.Text.Json;
using Kiln;

namespace CropsTest;

public sealed class CropsTestMod : Mod
{
    private const double X = 3024.25, Z = 1548.25;
    private int _pass, _fail;
    private readonly List<CropStageEvent> _events = [];

    private string StatePath => Path.Combine(Context.DataDirectory, "crops-state.txt");

    public override void OnLoad() => _ = Run();

    private void Check(bool ok, string name, string detail)
    {
        if (ok) { _pass++; Context.Log.Info($"crops-test: PASS {name} {detail}"); }
        else { _fail++; Context.Log.Warn($"crops-test: FAIL {name} {detail}"); }
    }

    private void Info(string m) => Context.Log.Info($"crops-test: INFO {m}");

    private async Task Next() => await Context.Scheduler.NextTick();

    private async Task Steps(int n) { for (var i = 0; i < n; i++) await Next(); }

    private static string Hex(byte[]? b) => b is null ? "none" : Convert.ToHexString(b);

    private async Task Run()
    {
        var phase = File.Exists(StatePath) ? "B" : "A";
        try
        {
            for (var i = 0; i < 24 * 300 && !(Spawn.Available && Spawn.WorldRunning && Build.Available && Build.Grid is not null); i++) await Next();
            await Steps(48);
            Info($"phase {phase}: rows queries.crops={Capabilities.Is(Crops.Capability)} ({Capabilities.Why(Crops.Capability)}) " +
                 $"world.keep_area={Capabilities.Is("world.keep_area")} abilities.harvest={Capabilities.Is("abilities.harvest")}");
            Types();
            if (!Capabilities.Is(Crops.Capability)) { Check(false, "crops.row", Capabilities.Why(Crops.Capability)); return; }
            Events.On<CropStageEvent>(e =>
            {
                _events.Add(e);
                Info($"event: {e}");
            });
            if (phase == "A") await PhaseA(); else await PhaseB();
        }
        catch (Exception e)
        {
            Check(false, "crops.run", e.ToString());
        }
        finally
        {
            Context.Log.Info($"crops-test: DONE phase={phase} pass={_pass} fail={_fail}");
        }
    }

    // What kiln.types has of the game's growth data on this build: the layout the row rests on.
    private void Types()
    {
        foreach (var name in new[] { "DynamicUpgrade", "DespawnLink", "OwnerRelationship", "Growth", "Upgrade", "Level" })
        {
            var t = GameTypes.Find("keen::ecs::" + name);
            if (t is null) { Info($"type {name}: not in kiln.types"); continue; }
            Info($"type {name}: size {t.Size} fields {string.Join(", ", t.Fields.Select(f => $"{f.Name}@{f.Offset}:{f.Type.Resolved.Size}"))}");
        }
    }

    private (int Soil, string Template) Config()
    {
        var path = Path.Combine(Context.DataDirectory, "crops-test.json");
        if (!File.Exists(path)) return (12, "T1_Plant_Growth_Cattails");
        using var doc = JsonDocument.Parse(File.ReadAllText(path));
        var soil = doc.RootElement.TryGetProperty("soil", out var s) && s.TryGetInt32(out var v) ? v : 12;
        var template = doc.RootElement.TryGetProperty("template", out var t) && t.GetString() is { Length: > 0 } n ? n : "T1_Plant_Growth_Cattails";
        return (soil, template);
    }

    private string Describe(EntityId e)
    {
        var r = Crops.Of(e);
        return $"{r} | part={r.Part} reason={r.Reason} crop={r.Crop} stage={r.Stage} level={r.StageLevel} index={r.StageIndex}/{r.StageCount} last={r.IsLastStage} " +
               $"cropTemplate={r.CropTemplateName} stageTemplate={r.StageTemplateName} name={r.DisplayName} ({r.DisplayNameSource}) planted={Crops.IsPlanted(e)}";
    }

    private void Raw(string label, EntityId e)
    {
        var info = Spawn.Inspect(e);
        Info($"{label} {e}: template={info?.TemplateName} parent={info?.Parent} " +
             $"DespawnLink={Hex(World.ReadBytes(e, "DespawnLink"))} OwnerRelationship={Hex(World.ReadBytes(e, "OwnerRelationship"))} " +
             $"DynamicUpgrade={Hex(World.ReadBytes(e, "DynamicUpgrade"))} Level={Hex(World.ReadBytes(e, "Level"))}");
    }

    private async Task<double?> Ground(double x = X, double z = Z)
    {
        var area = Build.BoxAround(new WorldPosition(x, 900, z), 12, 60, 12);
        if (!await Build.Load(area, TimeSpan.FromSeconds(60))) { Check(false, "crops.ground", "Build.Load timed out"); return null; }
        var from = new WorldPosition(x, 960, z);
        for (var i = 0; i < 24 * 20; i++)
        {
            var r = Queries.GroundBelow(from, 120);
            if (r is { Ok: true, Hit: { } hit }) return hit.Position.Y;
            if (!r.Ok && r.Reason is not ("BudgetExceeded" or "NotLoaded")) { Check(false, "crops.ground", $"the ground ray was refused: {r.Reason}"); return null; }
            await Next();
        }
        Check(false, "crops.ground", "no ground answer in 20 s");
        return null;
    }

    private async Task<EntityId?> PlantRoot(string template, int soil, double ground, double x = X, double z = Z)
    {
        // a soil patch on the surface layer (not transient: the root must still have its soil after a restart)
        var cell = Build.CellOf(new WorldPosition(x, ground - 0.5, z));
        var box = new CellBox(cell.X - 3, cell.Y, cell.Z - 3, 7, 1, 7);
        var before = Build.Read(box);
        Info($"ground voxel under the plant before: {Build.ReadCell(cell)} (soil material to write: {soil})");
        var write = Build.Write(box, Enumerable.Repeat(Voxel.Of((byte)soil), (int)box.Count).ToArray(), new BuildOptions { Journal = false });
        Info($"soil patch: changed={write.Changed} verified={write.Verified} cells={write.CellsChanged} (was {string.Join(",", before.Take(4))}...)");
        await Steps(12);
        var root = await Spawn.Entity(template, new WorldPosition(x, ground + 0.05, z));
        Info($"root {template} spawned as {root} at {x}, {z}");
        return root;
    }

    // watch a root for up to `steps` steps; true as soon as it names a stage that exists
    private async Task<bool> WaitStage(EntityId root, int steps)
    {
        for (var i = 0; i < steps; i++)
        {
            await Next();
            if (!World.Exists(root)) { Info($"root {root} is gone after {i} steps"); return false; }
            var r = Crops.Of(root);
            if (r.Part == CropPart.Crop && !r.Stage.IsNone) { Info($"root {root} names stage {r.Stage} (level {r.StageLevel}) after {i} steps"); return true; }
        }
        return false;
    }

    private async Task PhaseA()
    {
        var (soil, template) = Config();
        var ground = await Ground();
        if (ground is not { } y) return;
        Info($"ground at y={y:F3}");
        if (Capabilities.Is("world.keep_area"))
        {
            var kept = World.KeepAreaLoaded(new WorldPosition(X, y, Z), 40, duration: TimeSpan.FromMinutes(30));
            Info($"keep area: ok={kept.Ok} reason={kept.Reason}");
        }
        // what an earlier run left on the plateau goes first (the lab world is a copy: nothing here is anybody's)
        var plateau = new WorldPosition(X, y, Z);
        foreach (var old in Crops.All(plateau, 30)) Info($"left from an earlier run (the world was saved and loaded since): {Describe(old.Entity)}");
        foreach (var old in Crops.All(plateau, 30)) Spawn.Destroy(old.Entity);
        foreach (var old in Spawn.FindByName("Cattails", plateau, 30, 50)) Spawn.Destroy(old);
        await Steps(24);
        Info($"cleaned the plateau: {Crops.All(plateau, 30).Count} crop(s) and {Spawn.FindByName("Cattails", plateau, 30, 50).Count} cattail entit(ies) left");
        var tpl = Spawn.Lookup(template);
        Check(tpl is not null, "crops.template", $"{template} -> {tpl?.Id}");
        if (tpl is null) return;
        var resource = ReflectedResources.Available ? ReflectedResources.Get(tpl.Id, "keen::ecs::TemplateResource") : null;
        if (resource is not null)
        {
            var text = resource.Describe(24);
            var at = text.IndexOf("allowedSoil", StringComparison.Ordinal);
            Info($"allowedSoil of {template}: {(at >= 0 ? text.Substring(at, Math.Min(700, text.Length - at)).Replace('\n', ' ') : "(not in the resource text)")}");
        }

        var root = await PlantRoot(template, soil, y);
        if (root is not { } r) return;
        var grown = await WaitStage(r, 24 * 40);
        Check(grown, "crops.root-has-stage", $"root {r} named a stage that exists: {grown}");
        if (!grown)
        {
            Info($"root now: exists={World.Exists(r)} DynamicUpgrade={Hex(World.ReadBytes(r, "DynamicUpgrade"))}");
            return;
        }

        var crop = Crops.Of(r);
        var stage = crop.Stage;
        Raw("the root", r);
        Raw("the stage", stage);
        var of = Crops.Of(stage);
        Info($"Crops.Of(stage): {Describe(stage)}");
        Check(of is { Part: CropPart.Stage } && of.Crop == r && of.Stage == stage && Crops.IsPlanted(stage) == true, "crops.stage", $"{of.Part} crop={of.Crop} (root {r})");
        Check(Crops.Of(r) is { Part: CropPart.Crop } && Crops.IsPlanted(r) == true, "crops.root", Describe(r));
        var all = Crops.All(new WorldPosition(X, y, Z), 50);
        Check(all.Any(c => c.Entity == r && c.Stage == stage), "crops.all", $"{all.Count} planted crop(s) within 50 m: {string.Join(", ", all.Select(c => $"{c.Entity}->{c.Stage}"))}");
        await Steps(12);
        Check(_events.Any(e => e.Crop == r && e.Stage == stage && e.Cause == CropStageCause.Appeared), "crops.event", $"{_events.Count} event(s); first for this crop: {_events.FirstOrDefault(e => e.Crop == r)}");

        // the same template, nobody planted it
        var wildEntity = EntityId.None;
        var stageTemplate = Spawn.Inspect(stage)?.Template;
        if (stageTemplate is { } guid)
        {
            var wild = await Spawn.Entity(guid, new WorldPosition(X + 3, y + 0.05, Z));
            wildEntity = wild;
            await Steps(24);
            var w = Crops.Of(wild);
            Raw("the wild plant", wild);
            Check(w.Part == CropPart.None && Crops.IsPlanted(wild) == false, "crops.wild", Describe(wild));
        }
        // whatever the world itself placed with that template (and any cattail it has)
        var named = Spawn.FindByName("Cattails", null, 0, 50);
        var worldPlaced = named.Where(e => e != stage && e != r).Take(20).ToList();
        var parts = worldPlaced.Select(e => Crops.Of(e).Part).GroupBy(p => p).Select(g => $"{g.Key}={g.Count()}").ToList();
        Info($"world-placed 'Cattails' entities: {worldPlaced.Count} -> {string.Join(", ", parts)}");
        Check(worldPlaced.All(e => Crops.Of(e).Part != CropPart.Stage || Crops.Of(e).Crop == r), "crops.world-placed", string.Join(", ", parts));
        // every plant the world itself placed (the loaded part of it): none may read as a stage of a crop that is not ours
        var scatter = Spawn.FindByName("Scatter_Loot", null, 0, 500).Where(e => e != wildEntity).ToList();
        var scatterParts = scatter.Select(e => Crops.Of(e)).ToList();
        var byPart = scatterParts.GroupBy(c => c.Part).Select(g => $"{g.Key}={g.Count()}");
        Check(scatterParts.All(c => c.Part != CropPart.Stage || c.Crop == r), "crops.world-scatter", $"{scatter.Count} 'Scatter_Loot' entities in the loaded world: {string.Join(", ", byPart)}");

        // the crop was reported once in this world, not again at each pass over the world (the watch keeps what it saw per
        // server world session)
        var appeared = _events.Count(e => e.Crop == r && e.Cause == CropStageCause.Appeared);
        Check(appeared == 1, "crops.event-once", $"{appeared} Appeared event(s) for root {r} since it was planted");

        // growth: raise the root's Level by a tracked write; the game's upgrade program spawns the next stage (a new entity),
        // and the event says Grew
        var first = _events.Count(e => e.Crop == r);
        try
        {
            var w = await World.WriteField(r, "Level", "dataStorage[0]", 3u);
            Info($"Level.dataStorage[0] = 3: {w}");
        }
        catch (Exception e) { Info($"the level write threw {e.GetType().Name}: {e.Message}"); }
        for (var i = 0; i < 24 * 40 && _events.Count(e => e.Crop == r) < first + 1; i++) await Next();
        await Steps(6);
        var mine = _events.Where(e => e.Crop == r).ToList();
        var grew = mine.FirstOrDefault(e => e.Cause == CropStageCause.Grew);
        if (grew is not null) Raw("the grown stage", grew.Stage);
        Check(grew is not null && grew.StageLevel == 3 && Crops.Of(grew.Stage).Part == CropPart.Stage && !World.Exists(stage), "crops.grew",
            $"{(grew is null ? "no Grew event" : grew.ToString())}; the first stage {stage} exists: {World.Exists(stage)}");
        Info($"events for the root: {string.Join(" | ", mine)}");
        Info($"the root now: {Describe(r)}");
        Check(mine.Count >= 1, "crops.events-for-root", $"{mine.Count}");
        // the same at the lab world's base (3790, 1440: loaded by the base), and a barrel at each place to tell "crops are not
        // saved" from "nothing spawned out there is saved"
        var sites = new List<string> { $"plateau;{X};{y};{Z};{r.Value};{Crops.Of(r).Stage.Value};{(await Spawn.Entity("Prop_Deco_Steppeprops_Barrel_01", new WorldPosition(X + 8, y + 0.05, Z))).Value}" };
        const double BX = 3790.25, BZ = 1440.25;
        if (await Ground(BX, BZ) is { } by)
        {
            if (Capabilities.Is("world.keep_area")) World.KeepAreaLoaded(new WorldPosition(BX, by, BZ), 40, duration: TimeSpan.FromMinutes(30));
            foreach (var old in Crops.All(new WorldPosition(BX, by, BZ), 30)) Spawn.Destroy(old.Entity);
            await Steps(24);
            var baseRoot = await PlantRoot(template, soil, by, BX, BZ);
            if (baseRoot is { } br && await WaitStage(br, 24 * 40))
            {
                Raw("the base root", br);
                sites.Add($"base;{BX};{by};{BZ};{br.Value};{Crops.Of(br).Stage.Value};{(await Spawn.Entity("Prop_Deco_Steppeprops_Barrel_01", new WorldPosition(BX + 8, by + 0.05, BZ))).Value}");
            }
        }
        Info($"sites: {string.Join(" | ", sites)}");
        Directory.CreateDirectory(Context.DataDirectory);
        File.WriteAllText(StatePath, template + "\n" + string.Join("\n", sites) + "\n");
    }

    private async Task PhaseB()
    {
        var lines = File.ReadAllLines(StatePath);
        var template = lines[0];
        var any = false;
        foreach (var line in lines.Skip(1).Where(l => l.Length > 0))
        {
            var f = line.Split(';');
            var at = new WorldPosition(double.Parse(f[1]), double.Parse(f[2]), double.Parse(f[3]));
            var (oldRoot, oldStage, oldBarrel) = (new EntityId(uint.Parse(f[4])), new EntityId(uint.Parse(f[5])), new EntityId(uint.Parse(f[6])));
            if (Capabilities.Is("world.keep_area")) World.KeepAreaLoaded(at, 40, duration: TimeSpan.FromMinutes(30));
            Info($"{f[0]}: before the restart root {oldRoot}, stage {oldStage}, barrel {oldBarrel}");
            IReadOnlyList<CropResult> all = [];
            for (var i = 0; i < 24 * 60; i++)
            {
                await Next();
                all = Crops.All(at, 30);
                if (all.Any(c => !c.Stage.IsNone)) break;
            }
            var barrels = Spawn.FindByName("Barrel_01", at, 30, 5);
            Info($"{f[0]}: after the restart: crops {string.Join(" | ", all.Select(c => $"{c.Entity}->{c.Stage} level {c.StageLevel}"))}; barrels {string.Join(",", barrels)}");
            var crop = all.FirstOrDefault(c => !c.Stage.IsNone);
            Check(crop is not null, $"crops.{f[0]}.back-after-restart", $"{all.Count} crop(s), one with a stage: {crop?.Entity}->{crop?.Stage}; barrel back: {barrels.Count > 0}");
            if (crop is null) continue;
            any = true;
            Raw("the root", crop.Entity);
            Raw("the stage", crop.Stage);
            var stage = Crops.Of(crop.Stage);
            Info($"Crops.Of(new stage): {Describe(crop.Stage)}");
            Check(stage.Part == CropPart.Stage && stage.Crop == crop.Entity, $"crops.{f[0]}.stage-after-restart", $"{stage.Part} crop={stage.Crop}");
            Info($"old ids: root {oldRoot} now {Crops.Of(oldRoot).Part}/{Crops.Of(oldRoot).Reason}, stage {oldStage} now {Crops.Of(oldStage).Part}/{Crops.Of(oldStage).Reason}; new root {crop.Entity}, new stage {crop.Stage}");
            Check(_events.Any(e => e.Crop == crop.Entity && e.Stage == crop.Stage), $"crops.{f[0]}.event-after-restart", $"{_events.Count} event(s) so far: {string.Join(" | ", _events)}");
        }
        if (any) File.Delete(StatePath);
    }
}
