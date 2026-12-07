// SPDX-License-Identifier: MIT
// The registry stage's mod order (registry P1 slice S11; P1-PLAN.md section 5.1). kiln.registry (kiln-content.dll) runs every
// mod's registry edits in Kiln.Host's runtime load order, the order players see in the launcher profile (the resolver's:
// required and optional dependencies, loadAfter, loadBefore, ties by id). Kiln.Host hands it over before the boot phase
// through the Kiln-internal kiln.internal.registry table (native/services/content/include/kiln_registry_host.h), so the
// stage has it wherever it runs (resources-ready, or with OnBoot in mode onBoot). Without the table (an older or missing
// kiln-content.dll) the stage runs in kiln.content's mod-folder order and registry.json says "folders".
// OnBoot authors keep their own order (required boot dependencies, then id; BootPhase.cs); where the two differ for mods that
// are both, kiln.log names the difference (coordinator ruling, 2026-11-20).
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Kiln.Host;

/// <summary>kiln.internal.registry v6 (kiln_registry_host.h), 104 bytes: field order is the table's. v1 (24 bytes) ends
/// after SetMode; ReadPass (v2, 32 bytes) is a runtime pass's read without the reading mod's own layers (review4 NS5); v3
/// (dev.32 LOOT-2, 80 bytes) prepares a Registries.Reauthor turn off the world thread and lands it on the tick; v4 (dev.32 round 3,
/// the Gate, 88 bytes) tells the Gate where a hot reload begins and ends (GateReload, which kiln-content passes on to
/// kiln.internal.gate); v5 (0.2.0-dev.32.2, 96 bytes) appends BalanceRevision and v6 (0.2.0-dev.32.17, host10s) ExportRevision, which
/// Kiln.Content's content sync reads (Kiln.Host does not).</summary>
[StructLayout(LayoutKind.Sequential)]
internal unsafe struct KilnRegistryHostApi
{
    public uint Size, Version;
    public delegate* unmanaged[Cdecl]<KilnStr, int> SetOrder;
    public delegate* unmanaged[Cdecl]<uint, int> SetMode;
    public delegate* unmanaged[Cdecl]<ulong, KilnStr, KilnStr, KilnStr, byte*, nuint, nuint*, int> ReadPass;
    public delegate* unmanaged[Cdecl]<ulong> Epoch;
    public delegate* unmanaged[Cdecl]<ulong, ulong, KilnStr, KilnStr, KilnStr, byte*, nuint, nuint*, int> ReadPassIn;
    public delegate* unmanaged[Cdecl]<KilnRegistryPassCall*, nuint, KilnRegistryTurnItem*, nuint, ulong, ulong*, uint*, int> Prepare;
    public delegate* unmanaged[Cdecl]<ulong, uint, RegistryLiveReply*, nuint, ulong*, nuint, uint*, int> Install;
    public delegate* unmanaged[Cdecl]<ulong, int> Discard;
    public delegate* unmanaged[Cdecl]<int> BuildReport;
    public delegate* unmanaged[Cdecl]<KilnStr, uint, int> GateReload;
    public delegate* unmanaged[Cdecl]<ulong> BalanceRevision;
    public delegate* unmanaged[Cdecl]<ulong> ExportRevision;
    // v7 (null-item): Kiln.Content reads these by offset (ContentSync's MissingTable); Kiln.Host never calls them
    public delegate* unmanaged[Cdecl]<ulong> MissingState;
    public delegate* unmanaged[Cdecl]<KilnStr, int> MissingIndex;
    public delegate* unmanaged[Cdecl]<int> MissingPrepare;
    public delegate* unmanaged[Cdecl]<uint*, uint, uint*, int> MissingList;

    public const string Name = "kiln.internal.registry";
    public const uint Version1 = 1, Version2 = 2, Version3 = 3, Version4 = 4, Version5 = 5, Version6 = 6, Version7 = 7;
    public const uint ModeResourcesReady = 0, ModeOnBoot = 1;
    public const uint SizeV2 = 32, SizeV3 = 80, SizeV4 = 88, SizeV5 = 96, SizeV6 = 104;
    public const uint GateReloadBegin = 1, GateReloadEnd = 2;
    public const uint InstallAnyway = 1;
}
/// <summary>kiln.internal.registry v3's KilnRegistryPassCall: one callback's IR of a re-authored pass.</summary>
[StructLayout(LayoutKind.Sequential)]
internal struct KilnRegistryPassCall
{
    public ulong Owner;
    public uint Point, Reserved;
    public KilnStr Ir;
}
/// <summary>kiln.internal.registry v3's KilnRegistryTurnItem: a retained change a turn takes out.</summary>
[StructLayout(LayoutKind.Sequential)]
internal struct KilnRegistryTurnItem
{
    public ulong Owner, Handle;
}

internal static unsafe class RegistryHost
{
    /// <summary>The order as set_order takes it: [{"mod", "version"}], every mod once, in order. A mod whose code uses the
    /// registry API carries "registry": true: the stage then decodes the game's base at resources-ready, before kiln.content
    /// writes packs into resident resource pages (review4 NS1). A mod whose code reads registry views carries "views": true: the
    /// stage then decodes the base at resources-ready too, so its first read finds it ready (dev.32 J1b); one whose manifest says
    /// "views": "advanced" carries "views": "advanced" instead: it reads only advanced views, and the stage prepares nothing for it.
    /// A mod of one side carries "side": "server" | "client": the join's
    /// registry fingerprint leaves out the fields it writes (docs/kiln/network.md "Registry boot values and order"). A mod built for
    /// the Gate carries "gate": 1 (GateGeneration.cs): its registry edits compose above every older mod's, in the store's stack band
    /// (DESIGN 3.2); a mod without it is generation 0, as before the Gate (its row's text is the same as before).</summary>
    internal static string OrderJson(IEnumerable<(string Id, string Version)> order, ISet<string>? registryUsers = null,
        IReadOnlyDictionary<string, ManifestSide>? sides = null, ISet<string>? viewReaders = null, ISet<string>? advancedViews = null,
        ISet<string>? gate = null, IReadOnlyDictionary<string, string>? inputs = null)
    {
        var a = new JsonArray();
        var seen = new HashSet<string>(StringComparer.Ordinal);
        foreach (var (id, version) in order)
        {
            if (!seen.Add(id)) continue;
            var row = new JsonObject { ["mod"] = id, ["version"] = version };
            if (registryUsers?.Contains(id) == true) row["registry"] = true;
            if (viewReaders?.Contains(id) == true) row["views"] = true;
            else if (advancedViews?.Contains(id) == true) row["views"] = "advanced";
            if (sides is not null && sides.TryGetValue(id, out var side) && side != ManifestSide.Both)
                row["side"] = side == ManifestSide.Client ? "client" : "server";
            if (gate?.Contains(id) == true) row["gate"] = 1;
            // start speed (dev.32 round 3): a registry user's code and inputs fingerprint (InputsFingerprint): the stage serves its
            // GameStart OnRegistry from a kept plan when this and every other input are those of the plan's start
            if (inputs is not null && inputs.TryGetValue(id, out var fp)) row["inputs"] = fp;
            a.Add(row);
        }
        return a.ToJsonString();
    }

    /// <summary>kiln.log's line when the registry's order and OnBoot's differ for mods that are in both (null: they agree).</summary>
    internal static string? OnBootDifference(IReadOnlyList<string> load, IReadOnlyList<string> onBoot)
    {
        var both = new HashSet<string>(load.Intersect(onBoot, StringComparer.Ordinal), StringComparer.Ordinal);
        var l = load.Where(both.Contains).ToList();
        var b = onBoot.Where(both.Contains).ToList();
        if (l.SequenceEqual(b, StringComparer.Ordinal)) return null;
        // the first pair the two orders put the other way round
        for (var i = 0; i < l.Count; i++)
            for (var j = i + 1; j < l.Count; j++)
                if (b.IndexOf(l[i]) > b.IndexOf(l[j]))
                    return $"registry: the registry stage runs {l[i]} before {l[j]} (Kiln.Host's load order: {string.Join(", ", l)}); " +
                           $"their OnBoot ran {l[j]} first (boot dependencies, then id: {string.Join(", ", b)})";
        return null;
    }

    /// <summary>Hands the load order (and the stage mode, when kiln.json asks for one) to kiln.registry. Never throws.</summary>
    public static void Run(Func<string, uint, nint> service, ModManager mods, string? mode, Action<LogLevel, string> log)
    {
        try
        {
            var t = (KilnRegistryHostApi*)service(KilnRegistryHostApi.Name, KilnRegistryHostApi.Version1);
            if (t == null)
            {
                log(LogLevel.Info, "registry: no kiln.internal.registry table (kiln-content.dll does not run the registry stage): nothing to hand over");
                return;
            }
            if (t->Version < KilnRegistryHostApi.Version1 || t->Version > KilnRegistryHostApi.Version7 || t->Size < 24 ||
                (t->Version == KilnRegistryHostApi.Version2 && t->Size != KilnRegistryHostApi.SizeV2) ||
                (t->Version == KilnRegistryHostApi.Version3 && t->Size != KilnRegistryHostApi.SizeV3) ||
                (t->Version == KilnRegistryHostApi.Version4 && t->Size != KilnRegistryHostApi.SizeV4) ||
                (t->Version == KilnRegistryHostApi.Version5 && t->Size != KilnRegistryHostApi.SizeV5) ||
                (t->Version == KilnRegistryHostApi.Version6 && t->Size != KilnRegistryHostApi.SizeV6) ||
                (t->Version == KilnRegistryHostApi.Version7 && t->Size != (uint)sizeof(KilnRegistryHostApi)))
            {
                log(LogLevel.Warn, $"registry: kiln.internal.registry is v{t->Version}, {t->Size} bytes, not v1, v2 of {KilnRegistryHostApi.SizeV2}, v3 of " +
                                   $"{KilnRegistryHostApi.SizeV3}, v4 of {KilnRegistryHostApi.SizeV4}, v5 of {KilnRegistryHostApi.SizeV5}, v6 of {KilnRegistryHostApi.SizeV6} or v7 of {sizeof(KilnRegistryHostApi)}: " +
                                   "the stage runs in the mod folders' order");
                return;
            }
            var order = mods.RegistryOrder();
            var users = mods.RegistryUsers();
            var (readers, advanced) = mods.ViewReaders();
            RegistryRuntime.ViewReaders = readers.Count > 0 || advanced.Count > 0;  // review of J1d: Kiln.Registry warms its view catalog
            var sides = new Dictionary<string, ManifestSide>(StringComparer.Ordinal);
            foreach (var mod in order) sides.TryAdd(mod.Id, mod.Side);
            var gate = mods.GateMods();
            var json = OrderJson(order.Select(m => (m.Id, m.Version)), users, sides, readers, advanced, gate, mods.RegistryInputs(users));
            var rc = NativeCalls.WithUtf8(json, s => t->SetOrder(s));
            log(rc == KilnAbi.Ok ? LogLevel.Info : LogLevel.Warn,
                rc == KilnAbi.Ok ? $"registry: stage order = Kiln.Host load order, {order.Count} mod(s), {users.Count} using the registry API, {readers.Count} reading registry views" +
                                   (advanced.Count > 0 ? $", {advanced.Count} reading advanced views only (\"views\": \"advanced\")" : "") +
                                   (gate.Count == 0 ? "" : $", {gate.Count} built for the Gate ({string.Join(", ", gate.Order(StringComparer.Ordinal))}: their edits stack above older mods')")
                                 : $"registry: set_order refused the load order (rc {rc})");
            StartReportNames(log);
            if (mode is null) return;
            var m = mode.Equals("onBoot", StringComparison.OrdinalIgnoreCase) ? KilnRegistryHostApi.ModeOnBoot
                : mode.Equals("resourcesReady", StringComparison.OrdinalIgnoreCase) ? KilnRegistryHostApi.ModeResourcesReady : uint.MaxValue;
            if (m == uint.MaxValue)
            {
                log(LogLevel.Warn, $"registry: kiln.json registry.stage \"{mode}\" is not onBoot or resourcesReady: the stage runs at resources-ready");
                return;
            }
            var mrc = t->SetMode(m);
            log(mrc == KilnAbi.Ok ? LogLevel.Info : LogLevel.Warn, $"registry: stage mode {mode} (rc {mrc})");
        }
        catch (Exception e)
        {
            log(LogLevel.Warn, $"registry: the load order was not handed over: {e.Message}");
        }
    }

    /// <summary>dev.32 (owner 11-29, option A): state/registry.json names its entries. Kiln.Registry's RegistryReportNames hands
    /// kiln.registry's set_names the names its entries' DisplayName gives; it is started here, by name (as Kiln.Api's DisplayNames
    /// starts its providers), so the file names them whichever mods load Kiln.Registry. No Kiln.Registry, or a kiln-content.dll
    /// without set_names: the rows keep their ids only. Never throws.</summary>
    internal static bool StartReportNames(Action<LogLevel, string> log)
    {
        try
        {
            var type = Type.GetType("Kiln.Registry.RegistryReportNames, Kiln.Registry");
            var register = type?.GetMethod("Register", System.Reflection.BindingFlags.Static | System.Reflection.BindingFlags.Public |
                                                       System.Reflection.BindingFlags.NonPublic, Type.EmptyTypes);
            var on = register?.Invoke(null, null) is true;
            log(LogLevel.Debug, on ? "registry: state/registry.json names its entries (Kiln.Registry's names)"
                                   : "registry: state/registry.json shows ids only (no Kiln.Registry, or no set_names in kiln-content.dll)");
            return on;
        }
        catch (Exception e) when (e is TypeLoadException or FileNotFoundException or FileLoadException or BadImageFormatException or
                                       MemberAccessException or System.Reflection.TargetInvocationException or TypeInitializationException)
        {
            log(LogLevel.Debug, $"registry: state/registry.json shows ids only: {e.Message}");
            return false;
        }
    }

    /// <summary>The Gate (review of G2): a hot reload of <paramref name="mods"/> begins (<see cref="KilnRegistryHostApi.GateReloadBegin"/>,
    /// before their old owners retire) or ends (<see cref="KilnRegistryHostApi.GateReloadEnd"/>, after their new copies loaded, or the
    /// reload was given up), through kiln.internal.registry v4's gate_reload, which kiln-content passes on to the Gate's mod_reload.
    /// Between the two the Gate keeps the old owners' holds armed and their one-time writes; without it a reload slower than one Gate
    /// turn looks like an unload. An older kiln-content.dll (v3 or less) or a core without the Gate: nothing to tell. Never throws.</summary>
    internal static void GateReload(Func<string, uint, nint> service, IEnumerable<string> mods, uint phase, Action<LogLevel, string> log)
    {
        try
        {
            var t = (KilnRegistryHostApi*)service(KilnRegistryHostApi.Name, KilnRegistryHostApi.Version4);
            if (t == null || t->Version < KilnRegistryHostApi.Version4 || t->Version > KilnRegistryHostApi.Version7 ||
                t->Size < KilnRegistryHostApi.SizeV4 || t->GateReload == null) return;
            foreach (var id in mods.Distinct(StringComparer.Ordinal))
            {
                var rc = NativeCalls.WithUtf8(id, s => t->GateReload(s, phase));
                if (rc != KilnAbi.Ok && rc != KilnAbi.ErrUnavailable)
                    log(LogLevel.Warn, $"reload {id}: the Gate was not told the reload {(phase == KilnRegistryHostApi.GateReloadBegin ? "begins" : "ended")} (rc {rc}): " +
                                       "a reload slower than one Gate turn may revert its live values");
            }
        }
        catch (Exception e)
        {
            log(LogLevel.Warn, $"reload: the Gate was not told of the reload: {e.Message}");
        }
    }

    /// <summary>After the boot phase: names where the registry's order and OnBoot's differ.</summary>
    public static void CompareWithOnBoot(ModManager mods, IReadOnlyList<string> onBoot, Action<LogLevel, string> log)
    {
        try
        {
            if (onBoot.Count < 2) return;
            if (OnBootDifference(mods.RegistryOrder().Select(m => m.Id).ToList(), onBoot) is { } line) log(LogLevel.Info, line);
        }
        catch (Exception e)
        {
            log(LogLevel.Warn, $"registry: the OnBoot order was not compared: {e.Message}");
        }
    }

    /// <summary>kiln.json's "registry": {"stage": "onBoot" | "resourcesReady"} (null: not set).</summary>
    internal static string? ModeOf(string kilnJson)
    {
        try
        {
            if (!File.Exists(kilnJson)) return null;
            var root = JsonNode.Parse(File.ReadAllText(kilnJson), documentOptions: new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
            return root?["registry"]?["stage"]?.GetValue<string>();
        }
        catch (Exception)
        {
            return null;
        }
    }
}

internal sealed partial class ModManager
{
    /// <summary>The runtime load order of this start's Kiln mods, as the resolver orders them (the order LoadAll loads them in):
    /// every enabled mod folder that resolves, dependencies first.</summary>
    internal List<(string Id, string Version, ManifestSide Side)> RegistryOrder()
    {
        var input = BootCandidates().Select(c => new ModCandidate { Manifest = c.Manifest, Directory = c.Directory }).ToList();
        var env = new ResolveEnvironment(_kilnVersion, _apiVersion, _options.Side, _options.HasFeature, ResolveEnvironment.NoneLoaded)
            { Hosting = _options.Side == ManifestSide.Client && _options.HostedServerMods, Capability = _options.Capability };
        return Resolver.Resolve(input, env).Order.Where(c => c.Manifest is not null).Select(c => (c.Manifest!.Id, c.Manifest!.Version, c.Manifest!.Side)).ToList();
    }

    /// <summary>Start speed (dev.32 round 3): what a mod's GameStart OnRegistry can depend on, as one SHA-256: every input file of its
    /// folder (its code included, by content; BootInputs' rules) and its configuration files (<c>&lt;configDir&gt;/&lt;id&gt;.json</c>, every
    /// <c>&lt;configDir&gt;/&lt;id&gt;-*.json</c> (Config.Register's named and side files) and <c>&lt;configDir&gt;/&lt;id&gt;/</c>, by their bytes). For a mod built for the Gate, equal fingerprints and equal other inputs (the
    /// stage's plan cache key) let the stage take the edits the callback made at the earlier start instead of calling it again; an older
    /// build's callback runs at every start (stage.cpp plan_bypass). Null: an input could not be read (the callback runs).</summary>
    internal static string? InputsFingerprint(string id, string directory, string? dataDirectory, string? configDirectory)
    {
        try
        {
            var folder = BootInputs.Read(directory, new[] { dataDirectory, configDirectory }.Where(d => d is not null).Select(d => d!).ToArray());
            if (folder.Error is not null) return null;
            using var hash = System.Security.Cryptography.IncrementalHash.CreateHash(System.Security.Cryptography.HashAlgorithmName.SHA256);
            hash.AppendData(System.Text.Encoding.UTF8.GetBytes("kiln-gamestart-inputs 1\n" + folder.Hash + "\n"));
            if (configDirectory is not null && Directory.Exists(configDirectory))
            {
                var files = new List<string>();
                if (File.Exists(Path.Combine(configDirectory, id + ".json"))) files.Add(Path.Combine(configDirectory, id + ".json"));
                // review of G2: Config.Register's other files of the mod, <id>-<name>.json and <id>[-<name>]-server|-client.json (a server
                // mod's usual file); another mod whose id starts "<id>-" adds its file here too, which only costs a miss
                files.AddRange(Directory.EnumerateFiles(configDirectory, id + "-*.json", SearchOption.TopDirectoryOnly)
                    .Where(f => Path.GetFileName(f).StartsWith(id + "-", StringComparison.Ordinal)));
                if (Directory.Exists(Path.Combine(configDirectory, id)))
                    files.AddRange(Directory.EnumerateFiles(Path.Combine(configDirectory, id), "*", SearchOption.AllDirectories));
                foreach (var f in files.Select(f => (Rel: Path.GetRelativePath(configDirectory, f).Replace('\\', '/'), Path: f)).OrderBy(f => f.Rel, StringComparer.Ordinal))
                {
                    hash.AppendData(System.Text.Encoding.UTF8.GetBytes("config " + f.Rel + "\n"));
                    hash.AppendData(System.Security.Cryptography.SHA256.HashData(File.ReadAllBytes(f.Path)));
                }
            }
            return Convert.ToHexStringLower(hash.GetHashAndReset());
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            return null;
        }
    }

    /// <summary>Each registry user's InputsFingerprint (one that cannot be read is left out: its callback runs).</summary>
    internal Dictionary<string, string> RegistryInputs(ISet<string> users)
    {
        var fps = new Dictionary<string, string>(StringComparer.Ordinal);
        try
        {
            var config = KilnPaths.Config is { Length: > 0 } c ? c : null;
            foreach (var (manifest, directory) in BootCandidates())
                if (users.Contains(manifest.Id) && InputsFingerprint(manifest.Id, directory, _dataDirectory, config) is { } fp) fps[manifest.Id] = fp;
        }
        catch (Exception) { /* fingerprints are an optimisation: a start without them composes as before */ }
        return fps;
    }

    /// <summary>Review of G4 (work-69): a mod built for the Gate that can write Content at run time (code, or blocks files whose rules
    /// Kiln.Blocks applies under its owner): those writes are its registry edits (native code_frontend.cpp), whose first one needs the
    /// registry's whole base. A mod built before the Gate writes the code band (false); one of data packs only has them lowered at the
    /// stage (false).</summary>
    internal static bool GateWritesContent(Manifest manifest, string directory)
    {
        if (GateGeneration.Of(manifest) != 1) return false;
        if (manifest.HasCode) return true;
        try { return Directory.Exists(Path.Combine(directory, "blocks")) && Directory.EnumerateFiles(Path.Combine(directory, "blocks"), "*.json").Any(); }
        catch (Exception) { return false; }  // an unreadable folder: none
    }

    /// <summary>The mods of this start built for the Gate (GateGeneration.Of is 1): the stage's order rows say "gate": 1 for them.</summary>
    internal HashSet<string> GateMods()
    {
        var gate = new HashSet<string>(StringComparer.Ordinal);
        try
        {
            foreach (var (manifest, _) in BootCandidates())
                if (GateGeneration.Of(manifest) == 1) gate.Add(manifest.Id);
        }
        catch (Exception) { /* manifests only: an unreadable one is generation 0, as before the Gate */ }
        return gate;
    }

    /// <summary>The mods whose code references Kiln.Registry's RegistryViews, from metadata only: the stage decodes the base for
    /// their first registry read at resources-ready, as for a registry user (dev.32 J1b). Those whose manifest says
    /// <c>"views": "advanced"</c> (they read only advanced views, which never need the registry's values) are the second set:
    /// the stage prepares nothing for them (TM2, owner).</summary>
    internal (HashSet<string> Readers, HashSet<string> Advanced) ViewReaders()
    {
        var readers = new HashSet<string>(StringComparer.Ordinal);
        var advanced = new HashSet<string>(StringComparer.Ordinal);
        try
        {
            foreach (var (manifest, directory) in RegistryCandidates())
                if (manifest.HasCode && RegistryDeclarations.ReadsViews(Path.Combine(directory, manifest.EntryAssembly)))
                    (manifest.Views == ManifestViews.Advanced ? advanced : readers).Add(manifest.Id);
        }
        catch (Exception) { /* metadata only: an unreadable folder reads no views, and the first read prepares the base */ }
        return (readers, advanced);
    }
    /// <summary>The mods whose code references the registry API (OnRegistry, Registries.Change/Read/Ready, or the older name
    /// Registry's), from metadata only: the
    /// stage prepares the game's base for them at resources-ready instead of at first use (review4 NS1). Review of G4: also every mod
    /// built for the Gate with code or blocks files (GateWritesContent): its Content.* writes and block rules are its registry edits
    /// (the code front-end), so its first one would otherwise prepare the base on the calling thread, the tick.</summary>
    internal HashSet<string> RegistryUsers()
    {
        var users = new HashSet<string>(StringComparer.Ordinal);
        try
        {
            var candidates = RegistryCandidates();
            var directories = candidates.Select(c => c.Directory).ToArray();
            foreach (var (manifest, directory) in candidates)
                if (GateWritesContent(manifest, directory) ||
                    (manifest.HasCode && RegistryDeclarations.UsesRegistry(Path.Combine(directory, manifest.EntryAssembly), directories)))
                    users.Add(manifest.Id);
        }
        catch (Exception) { /* metadata only: an unreadable folder is no registry user, and the stage stays lazy */ }
        return users;
    }
}
