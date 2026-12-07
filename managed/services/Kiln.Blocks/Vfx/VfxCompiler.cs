// SPDX-License-Identifier: MIT
// VfxBlock -> kiln.vfx's builder. The block serialises to the same JSON a data file has, and the builder is the one that runs at boot. The game lists VFX
// once at start, so a definition from code it has not seen is kept for the next start (status "pending"); from a data file it was already read at boot.
// A dedicated server has no builder and no VFX: the block still has its id and its length, which is all the data that names it needs there.
// Blocks.Define(name, VfxBlock, options) (since 0.2.0-dev.29, package 17a S2) lowers the same way and asks kiln.vfx's define_vfx_result
// instead of define_json: an answer (registered, accepted for the next start, refused with a code) in place of a status.
using System.Text.Json;
using System.Text.Json.Nodes;
using System.Text.Json.Serialization;

namespace Kiln;

internal static partial class Compiler
{
    /// <summary>The room for new VFX when the game's own count isn't known: its 2,048 less the 1,575 it has. The builder reads the real one.</summary>
    internal const int VfxRoom = 2048 - 1575;

    private static readonly JsonSerializerOptions VfxWrite = new()
    {
        PropertyNamingPolicy = JsonNamingPolicy.CamelCase,
        DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull,
        Converters = { new JsonStringEnumConverter(JsonNamingPolicy.CamelCase), new Vec3Converter() },
    };

    /// <summary>The block as the builder takes it, the same whichever way it was written.</summary>
    internal static JsonObject VfxDefinition(VfxBlock v) => (JsonObject)JsonSerializer.SerializeToNode(v, VfxWrite)!;

    private static BlockHandle DefineVfx(BlockContext ctx, Lowered low, string name, VfxBlock v)
    {
        ctx.Need(ClientsLevel.Mod, null, "a new VFX has to be on every player's game: the server does not send assets");
        CheckVfx(ctx, v);
        var mod = ctx.Mod.Id;
        var guid = BlockIds.Derive(mod, "vfx", v.Was ?? name);
        var definition = VfxDefinition(v);
        var (seconds, loops) = VfxTiming.Of(v);
        low.Json["vfx"] = guid.ToString();
        low.Json["definition"] = definition.DeepClone();
        low.Json["loops"] = loops;
        if (!loops) low.Json["seconds"] = Math.Round(seconds, 3);

        var handle = new VfxBlockHandle(mod, name, guid, v, VfxBlockStatus.NotHere);
        // from a data file: the bytes the boot build read, so an unchanged block is known to be the same one
        ctx.Mod.VfxRaw.Remove(name, out var raw);
        handle.Status = Build(ctx, low, name, raw ?? definition.ToJsonString(), guid);
        return handle;
    }

    /// <summary>One Blocks.Define(name, VfxBlock, options) call on this thread: its timing, and kiln.vfx's answer once
    /// <see cref="Build"/> asked for it.</summary>
    internal sealed class VfxAnswerScope(uint timing)
    {
        public uint Timing { get; } = timing;
        public DefinitionRegistrationResult? Result;
    }

    [ThreadStatic] private static VfxAnswerScope? _answer;

    /// <summary>Blocks.Define(name, VfxBlock, options): the lowering of <see cref="Define{T}"/> with kiln.vfx's answer. The block is
    /// the mod's (its handle, its lowered JSON, a name other blocks can use) only when the answer is Registered or
    /// AcceptedNextStart; a refusal leaves nothing behind.</summary>
    internal static DefinitionRegistrationResult DefineVfxWithAnswer(ModBlocks mod, string name, VfxBlock block, uint timing)
    {
        if (KindTransaction.Current is not null)
            throw new InvalidOperationException($"vfx {name}: a VFX defined with an answer is not part of a block kind's plan: define it in the mod's own code");
        if (KindApply.NameReserved(mod, name)) throw new BlockError(name, null, "the name belongs to a block kind's pending or applied plan");
        var scope = new VfxAnswerScope(timing);
        var outer = _answer;
        _answer = scope;
        BlockHandle handle;
        Lowered low;
        string label;
        try
        {
            (handle, low, label) = Lower(mod, name, block);
        }
        finally
        {
            _answer = outer;
        }
        var result = scope.Result ?? throw new InvalidOperationException($"vfx {name}: kiln.vfx gave no answer");
        if (result.Ok)
        {
            low.Commit();
            mod.Handles[name] = handle;
            mod.Lowered[name] = low.Json;
            mod.ReportDirty = true;
            BlocksBridge.Log(LogLevel.Info, $"blocks: {mod.Id}: {label} -> {low.Summary()} ({result.State})");
        }
        else
        {
            BlocksBridge.Log(LogLevel.Info, $"blocks: {mod.Id}: {label}: {result.State} ({result.Code}): {result.Reason}");
        }
        VfxBudgetWatch.Defined(mod.Id, result);
        return result;
    }

    // kiln.vfx's define_vfx_result for the block: a bad block throws by field as define_json's errors do; every other answer is the result.
    private static VfxBlockStatus BuildWithAnswer(BlockContext ctx, Lowered low, string name, string blockJson, Guid guid, VfxAnswerScope scope)
    {
        var mod = ctx.Mod;
        var document = $"{{\"format\":1,\"mod\":{JsonSerializer.Serialize(mod.Id)},\"dir\":{JsonSerializer.Serialize(BlocksBridge.ModDirectory(mod.Id))},\"block\":{blockJson}}}";
        var a = VfxDefinitions.Define(mod.Owner, name, document, scope.Timing);
        if (a.Rc == VfxNative.InvalidArgument)
        {
            var (field, text) = Field(a.Reason ?? "kiln.vfx refused the definition and did not say why", name);
            throw new BlockError(ctx.Block, field, text);
        }
        if (a.Rc == VfxNative.Unavailable) throw VfxCaps.Off(VfxCaps.RegistrationRow, a.Reason ?? "kiln.vfx's result-bearing definitions are off");
        if (a.Rc != VfxNative.Ok) throw new InvalidOperationException($"vfx {name}: kiln.vfx answered {a.Rc}{(a.Reason is { } why ? ": " + why : "")}");
        var result = DefinitionRegistration.ToResult(a.Reply, a.Report);
        if (result.Definition != guid)
            throw new InvalidOperationException($"vfx {name}: kiln.vfx answered for {result.Definition}, and Kiln.Blocks has {guid}: this is a bug");
        scope.Result = result;
        if (result.Ok) Reskins.Registered(mod.Id);  // a block of the mod's is with kiln.vfx: its next unload is told again
        low.Json["status"] = result.State switch
        {
            DefinitionRegistrationState.Registered => "registered",
            DefinitionRegistrationState.AcceptedNextStart => "pending",
            _ => "refused",
        };
        return result.State switch
        {
            DefinitionRegistrationState.Registered => VfxBlockStatus.Registered,
            DefinitionRegistrationState.AcceptedNextStart => VfxBlockStatus.Pending,
            _ => VfxBlockStatus.NotHere,
        };
    }

    private static VfxBlockStatus Build(BlockContext ctx, Lowered low, string name, string blockJson, Guid guid)
    {
        if (_answer is { } answer) return BuildWithAnswer(ctx, low, name, blockJson, guid, answer);
        var mod = ctx.Mod;
        var status = VfxNative.BuildStatusJson();
        if (status == null)
        {
            // Nothing is built on this side. What would overflow a client's game is still the author's to hear.
            var count = Blocks.AllMods.Sum(m => m.Handles.Values.Count(h => h is BlockHandle<VfxBlock> && h.Name != name));
            if (count >= VfxRoom)
                throw new BlockError(ctx.Block, null, $"over the game's limit: it has room for {VfxRoom} new VFX across all mods, and {count} are defined already. A client refuses a whole mod that does not fit");
            return VfxBlockStatus.NotHere;
        }
        foreach (var refused in VfxRefusals(status, mod.Id)) throw new BlockError(ctx.Block, null, refused);

        var document = $"{{\"format\":1,\"mod\":{JsonSerializer.Serialize(mod.Id)},\"dir\":{JsonSerializer.Serialize(BlocksBridge.ModDirectory(mod.Id))},\"vfx\":{{{JsonSerializer.Serialize(name)}:{blockJson}}}}}";
        var report = VfxNative.DefineJson(document, mod.Owner) ?? "";
        var (result, problem, warnings) = ReadVfxReport(report, name, guid);
        foreach (var w in warnings) low.AfterCommit(() => BlocksBridge.Log(LogLevel.Warn, $"blocks: {mod.Id}: vfx {name}: {w}"));
        if (problem != null) throw new BlockError(ctx.Block, problem.Value.Field, problem.Value.Text);
        // a block of the mod's is with kiln.vfx (the budget counts its VFX as the mod's again): its next unload is told again
        Reskins.Registered(mod.Id);
        low.Json["status"] = result.ToString().ToLowerInvariant();
        if (result == VfxBlockStatus.Pending)
            low.AfterCommit(() =>
            {
                // a block the mod's baked file has: every start builds the baked one, so the author needs a rebuild, not a restart
                var (text, toast) = VfxNative.PendingNote("vfx", name, mod.Id,
                    VfxNative.BakedNames(BlocksBridge.ModDirectory(mod.Id), mod.Id).Contains($"vfx/{name}"));
                lock (mod.Warnings)
                    if (!mod.Warnings.Contains(text)) mod.Warnings.Add(text);
                mod.ReportDirty = true;
                BlocksBridge.Log(LogLevel.Warn, $"blocks: {mod.Id}: {text}");
                Hud.Toast(toast, ToastKind.Warning, 8);
            });
        return result;
    }

    /// <summary>What the start's build refused of a mod, which reads the same to an author whichever block they look at: over a limit, or a manifest that does not fit.</summary>
    internal static IEnumerable<string> VfxRefusals(string statusJson, string mod)
    {
        if (JsonNode.Parse(statusJson)?["refusedMods"] is not JsonArray refused) yield break;
        foreach (var x in refused)
            if (x?.GetValue<string>() is { } text && text.StartsWith(mod + ":", StringComparison.Ordinal)) yield return text;
    }

    /// <summary>The builder's report on one block (docs/kiln/services/vfx-cook.md): its status, or what is wrong by field.</summary>
    internal static (VfxBlockStatus Status, (string? Field, string Text)? Problem, List<string> Warnings) ReadVfxReport(string report, string name, Guid guid)
    {
        var warnings = new List<string>();
        JsonObject? doc;
        try { doc = JsonNode.Parse(report) as JsonObject; }
        catch (JsonException) { doc = null; }
        if (doc == null) return (VfxBlockStatus.NotHere, (null, $"kiln.vfx gave no report: {report}"), warnings);
        foreach (var w in doc["warnings"] as JsonArray ?? []) warnings.Add(Field(w?.GetValue<string>() ?? "", name).Text);
        foreach (var e in doc["errors"] as JsonArray ?? [])
        {
            var (field, text) = Field(e?.GetValue<string>() ?? "", name);
            return (VfxBlockStatus.NotHere, (field, text), warnings);
        }
        foreach (var r in doc["refusedMods"] as JsonArray ?? [])
            return (VfxBlockStatus.NotHere, (null, r?.GetValue<string>() ?? "refused"), warnings);
        foreach (var b in doc["blocks"] as JsonArray ?? [])
        {
            if ((string?)b?["name"] != name) continue;
            if (Guid.TryParse((string?)b?["guid"], out var built) && built != guid)
                return (VfxBlockStatus.NotHere, (null, $"kiln.vfx built it as {built}, and Kiln.Blocks has {guid}: this is a bug"), warnings);
            return ((string?)b?["status"] == "registered" ? VfxBlockStatus.Registered : VfxBlockStatus.Pending, null, warnings);
        }
        return (VfxBlockStatus.NotHere, (null, "kiln.vfx did not build it and did not say why"), warnings);
    }

    // "frost-fx: code: vfx.frost_burst.particles[0].maxCount: 4097 is outside 1..4096" -> the field and what is wrong.
    private static (string? Field, string Text) Field(string message, string name)
    {
        var at = message.IndexOf($"vfx.{name}", StringComparison.Ordinal);
        if (at < 0) return (null, message);
        var rest = message[(at + 4 + name.Length)..].TrimStart('.');
        var colon = rest.IndexOf(": ", StringComparison.Ordinal);
        if (colon < 0) return (null, rest.TrimStart(':', ' '));
        return colon == 0 ? (null, rest[2..]) : (rest[..colon], rest[(colon + 2)..]);
    }

    // The builder's rules, for the side that has no builder: a mistake should not wait for someone to start a client. The words are the builder's.
    private static void CheckVfx(BlockContext ctx, VfxBlock v)
    {
        void Fail(string field, string text) => throw new BlockError(ctx.Block, field, text);
        void Between(string field, double? x, double lo, double hi)
        {
            if (x is { } n && (!double.IsFinite(n) || n < lo || n > hi)) Fail(field, $"{n} is outside {lo}..{hi}");
        }
        void Not(string field, double? x, double lo)
        {
            if (x is { } n && (!double.IsFinite(n) || n < lo)) Fail(field, $"{n} is less than {lo}");
        }
        void Colour(string field, string? c)
        {
            var t = c?.TrimStart('#');
            if (c != null && (t!.Length is not (3 or 6) || !t.All(char.IsAsciiHexDigit))) Fail(field, $"\"{c}\" is not a colour: #rrggbb");
        }
        var particles = v.Particles ?? [];
        if (particles.Count == 0 && v.Light == null) Fail("particles", "nothing to draw: give it particles or a light");
        if (particles.Count * 2 + (v.Light != null ? 1 : 0) > 55) Fail("particles", $"too many: {particles.Count * 2 + (v.Light != null ? 1 : 0)} particle entries (two for each block, one for a light), at most 55");
        if (v.CullDistance is { } cull && (cull.Min <= 0 || cull.Max <= 0 || cull.Min > cull.Max)) Fail("cullDistance", "must be above 0, near before far");
        for (var i = 0; i < particles.Count; i++)
        {
            var p = particles[i];
            var at = $"particles[{i}]";
            if ((p.Burst ?? 0) == 0 && (p.Rate ?? 0) <= 0) Fail(at, "spawns nothing: give it a burst or a rate");
            Between($"{at}.burst", p.Burst, 0, 65535);
            Not($"{at}.rate", p.Rate, 0);
            Not($"{at}.duration", p.Duration, 0);
            Not($"{at}.delay", p.Delay, 0);
            if (p.Loop == true && (p.Duration ?? 0) <= 0) Fail($"{at}.loop", "a loop needs a duration above 0");
            Between($"{at}.maxCount", p.MaxCount, 1, 4096);
            if (p.Lifetime is { } life && life.Min <= 0) Fail($"{at}.lifetime", "must be above 0");
            if (p.Spread is { Word: null } cone) Between($"{at}.spread.cone", cone.Degrees, 0, 180);
            Not($"{at}.spawnRadius", p.SpawnRadius, 0);
            if (p.Shape != null && p.SpawnRadius != null) Fail($"{at}.shape", "say either shape or spawnRadius (a sphere): not both");
            if (p.Shape is { } shape)
            {
                if (!float.IsFinite(shape.A) || !float.IsFinite(shape.Size.X) || !float.IsFinite(shape.Size.Y) || !float.IsFinite(shape.Size.Z) || shape.A < 0 || shape.A > 1e6f || shape.Size.X < 0 || shape.Size.X > 1e6f || shape.Size.Y < 0 || shape.Size.Y > 1e6f || shape.Size.Z < 0 || shape.Size.Z > 1e6f) Fail($"{at}.shape", "sizes must be finite and within 0..1000000");
                if (shape.Inner is { } inner && (!float.IsFinite(inner) || inner < 0 || inner > shape.A)) Fail($"{at}.shape.inner", "must be between 0 and the radius");
            }
            if (p.Stretch != null && p.Align != ParticleAlign.Velocity) Fail($"{at}.stretch", "stretches along the velocity: it needs \"align\": \"velocity\"");
            Between($"{at}.stretch", p.Stretch, 0, 100);
            if (p.Align == ParticleAlign.Velocity && (p.FaceCamera == false || (p.Mesh == ParticleMesh.QuadXz && p.FaceCamera != true)))
                Fail($"{at}.align", "\"velocity\" turns a camera-facing quad: it needs faceCamera (a \"quad\" mesh faces the camera unless it says otherwise)");
            if (p.Shader is { } shader)
            {
                if (!shader.File.EndsWith(".spv", StringComparison.OrdinalIgnoreCase)) Fail($"{at}.shader", $"\"{shader.File}\" is not a compiled .spv in your mod (build it with kiln-vfxcook shader build)");
                if (shader.File.StartsWith('/') || shader.File.Contains("..", StringComparison.Ordinal) || shader.File.Contains(':')) Fail($"{at}.shader", $"\"{shader.File}\" must be relative, inside the mod's folder");
                if (shader.Constants != null && shader.Constants.Any(x => !float.IsFinite(x) || MathF.Abs(x) > 1e6f)) Fail($"{at}.shader.constants", "numbers must be finite and within -1000000..1000000");
                if (shader.Constants is { Count: > 8 }) Fail($"{at}.shader.constants", "up to 8 numbers");
            }
            Not($"{at}.drag", p.Drag, 0);
            Not($"{at}.intensity", p.Intensity, 0);
            Not($"{at}.depthFade", p.DepthFade, 0);
            Between($"{at}.emissive", p.Emissive, 0, 1);
            if (p.Texture is { } tex && !tex.File.EndsWith(".png", StringComparison.OrdinalIgnoreCase)) Fail($"{at}.texture", $"\"{tex.File}\" is not a PNG in your mod");
            if (p.Texture is { } rel && (rel.File.StartsWith('/') || rel.File.Contains("..", StringComparison.Ordinal) || rel.File.Contains(':'))) Fail($"{at}.texture", $"\"{rel.File}\" must be relative, inside the mod's folder");
            if (p.Flipbook is { } flip)
            {
                Between($"{at}.flipbook.columns", flip.Columns, 1, 1024);
                Between($"{at}.flipbook.rows", flip.Rows, 1, 1024);
            }
            if (p.Color is { One: { } one }) Colour($"{at}.color", one);
            foreach (var c in p.Color?.List ?? []) Colour($"{at}.color", c);
        }
        if (v.Light is { } light)
        {
            Colour("light.color", light.Color);
            if (light.Radius is <= 0) Fail("light.radius", $"{light.Radius} must be more than 0");
            Not("light.brightness", light.Brightness, 0);
            Not("light.lifetime", light.Lifetime, 0);
            Between("light.flicker", light.Flicker, 0, 1);
            Between("light.fog", light.Fog, 0, 1);
        }
    }
}
