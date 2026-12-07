// SPDX-License-Identifier: MIT
// kiln.mod.json, manifest v2 (backward compatible with v1: id, name, version, apiVersion, entryAssembly, entryType,
// side; "clients" and "kilnBuild" added later; entryAssembly is optional since dev.22: a mod of data only has none).
// Self-contained (System.Text.Json + SemVer.cs + KilnBuild.cs): Kiln.Sdk's build
// task compiles this file too.
// Schema: schema/kiln.mod.schema.json. Docs: docs/kiln/modding/manifest.md.
using System.Text.Json;
using System.Text.RegularExpressions;

namespace Kiln.Host;

internal enum ManifestSide
{
    Server = 0,
    Client = 1,
    Both = 2,
}

/// <summary>What a player's game needs to join a server that runs the mod (<c>"clients"</c>).</summary>
internal enum ManifestClients
{
    /// <summary>Nothing: vanilla clients join (server-side logic, replicated through the game's own paths).</summary>
    None = 0,
    /// <summary>Kiln on the client (it receives the mod's definitions, e.g. new items, from the server), not the mod.</summary>
    Kiln = 1,
    /// <summary>The mod itself on the client (assets, client code): delivered by the server's modpack.</summary>
    Mod = 2,
}

/// <summary><c>"views"</c> of kiln.mod.json (0.2.0-dev.32): what a mod whose code uses registry views needs at a start.</summary>
internal enum ManifestViews
{
    /// <summary>The default: the registry prepares its values while the game loads, so the mod's first stable view read is ready.</summary>
    Prepare = 0,
    /// <summary>The mod reads only advanced views (the game's data by type), which never need the registry's values: the start
    /// prepares nothing for it.</summary>
    Advanced = 1,
}

/// <summary><c>"boot"</c> of kiln.mod.json: none, <c>true</c> (a failure drops the mod's boot content) or <c>"required"</c> (a failure stops the start).</summary>
internal enum ManifestBoot
{
    None = 0,
    Optional = 1,
    Required = 2,
}

internal sealed record ManifestDependency(string Id, string RangeText, VersionRange Range, bool Optional);

internal sealed record ManifestIncompatibility(string Id, string RangeText, VersionRange Range);

internal sealed record ManifestTests(bool AutoRun, int TimeoutSeconds, string? Filter);

/// <summary>What a mod says it changes when players join (<c>"joinEffects"</c>, 0.2.0-dev.32.27): the <see cref="Changes"/> codes
/// it names (<c>characters</c>, <c>world</c>) and its own words for what it does, by language tag as written
/// (<see cref="Description"/>: a plain text is <c>{"en": text}</c>; a map always has <c>en</c>, the text shown where a language has
/// none; empty when absent or not read). Kiln.Host only reads and keeps it: the launcher's server Mods page and pack-on-server asks
/// show it (kiln_manage::server::effects), and it never decides whether a mod loads.</summary>
internal sealed record ManifestJoinEffects(IReadOnlyList<string> Changes, IReadOnlyDictionary<string, string> Description);

/// <summary>One version's notes from the mod's <c>"changelog"</c> (<see cref="Manifest.ParseChangelog"/>): the version normalized
/// (<c>1.2</c> is <c>1.2.0</c>), the release day as written (<c>yyyy-MM-dd</c>) or null, and the plain-text notes as written. Kiln.Host
/// only reads and keeps it: Kiln.Ui's What's new shows it and ModInfo.Changelog hands it to mods; it never decides whether a mod loads.
/// Defined here, not in Kiln.Api, because Kiln.Sdk compiles this file too.</summary>
internal sealed record ManifestChangelogEntry(string Version, string? Date, IReadOnlyList<string> Notes);

/// <summary>Where a mod's author publishes new versions (<c>"updates"</c>): a GitHub repository (<see cref="Repository"/>,
/// <see cref="TagPattern"/>, <see cref="Asset"/>, <see cref="Channel"/>) or one file of a Nexus Mods page
/// (<see cref="GameId"/>, <see cref="ModId"/>, <see cref="FileChainId"/>). Kiln.Host only reads and keeps it: the
/// launcher and <c>kiln updates check</c> use it, nothing in the game does, and it never decides whether a mod loads.</summary>
internal sealed record ManifestUpdates(string Provider)
{
    public string? Repository { get; init; }
    public string? TagPattern { get; init; }
    public string? Asset { get; init; }
    public string? Channel { get; init; }
    public int GameId { get; init; }
    public long ModId { get; init; }
    public string? FileChainId { get; init; }
}

internal sealed class Manifest
{
    public const string FileName = "kiln.mod.json";

    /// <summary>Ids a mod may depend on that are not mods: <c>kiln</c> (the native core's version).</summary>
    public const string KilnId = "kiln";

    public static readonly Regex IdPattern = new("^[a-z0-9][a-z0-9._-]{0,63}$", RegexOptions.CultureInvariant);
    // "native" and "permissions" would collide with <configDir>/native.json and permissions.json.
    private static readonly HashSet<string> Reserved = ["kiln", "kiln.api", "game", "enshrouded", "native", "permissions"];

    /// <summary>Ids starting with this are refused: Kiln's mod values give every native owner the namespace "native." plus
    /// a hash of its name (kiln.mod-values), and a mod's manifest id is its namespace, so the two never meet.</summary>
    public const string NativeNamespacePrefix = "native.";

    private static readonly HashSet<string> Known =
    [
        "$schema", "id", "name", "version", "authors", "author", "description", "license", "url", "apiVersion", "side",
        "clients", "dependencies", "loadBefore", "loadAfter", "incompatible", "features", "entryAssembly", "entryType", "exports",
        "advanced", "native", "tests", "kilnBuild", "writes", "boot", "updates",
        "gate",  // 0.2.0-dev.32 round 3: 0 or 1, the Gate's generation of the mod (Kiln.Sdk writes 1; GateGeneration.cs)
        "steamMessages",  // 0.2.0-dev.30.3: the mod opens its own Steam peer message leases (Kiln.Network's SteamMessages)
        "systems",  // dev.29 06a: {"replaces": [program names]}, a declaration for tools (Kiln.Systems); the host only accepts it
        "views",  // 0.2.0-dev.32: "prepare" (default) or "advanced" (the mod reads only advanced registry views)
        "icon",  // 0.2.0-dev.32.2 UI: the mod's icon, a PNG in the mod folder (ParseIcon)
        "built",  // 0.2.0-dev.32.17: the UTC time Kiln.Sdk built the mod (artifact metadata, not game compatibility)
        "joinEffects",  // 0.2.0-dev.32.27: what the mod changes when players join (ParseJoinEffects); the launcher's asks read it
        "changelog",  // since 0.2.0-dev.32.28: the mod's own notes per version (ParseChangelog); Kiln.Ui's What's new reads them
    ];

    /// <summary>The warning for a <c>"built"</c> that is not a UTC time (kiln-manage's manifest.rs has the same text).</summary>
    internal const string BuiltWarning = "built must be the UTC time Kiln.Sdk built the mod (yyyy-MM-ddTHH:mm:ssZ) (ignored)";

    /// <summary>A UTC time as <c>"built"</c> holds it (ASCII digits only, as manifest.rs reads it).</summary>
    private static readonly Regex BuiltTime = new(@"\A[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z\z", RegexOptions.CultureInvariant);

    /// <summary>A component's short name, as kiln.world takes it in <c>"writes"</c>.</summary>
    private static readonly Regex ComponentName = new(@"\A[A-Za-z0-9_]{1,120}\z", RegexOptions.CultureInvariant);

    /// <summary>The most entries <c>"writes"</c> may hold, a repeated name counted each time (kiln.world: boot_programs.h,
    /// kBootWrites; the schema's maxItems). The same rule in the same order as the native reader
    /// (native/services/world/tests/parity.json holds the cases both readers are tested on).</summary>
    public const int MaxWrites = 64;

    public required string Id { get; init; }
    public required string Name { get; init; }
    public required string Version { get; init; }
    public required SemVersion ParsedVersion { get; init; }
    public required string ApiVersion { get; init; }
    public required VersionRange ApiRange { get; init; }
    /// <summary>The mod's assembly (<c>"entryAssembly"</c>); empty for a mod of data only (content packs, assets), which
    /// has no code: Kiln.Host loads it as a mod with nothing to run, so it takes its place in the load order and its
    /// data packs apply.</summary>
    public string EntryAssembly { get; init; } = "";

    public bool HasCode => EntryAssembly.Length > 0;
    public string? EntryType { get; init; }
    public ManifestSide Side { get; init; } = ManifestSide.Server;

    /// <summary>What joining players need; default from <see cref="Side"/>: server → none, client/both → mod.</summary>
    public ManifestClients Clients { get; init; } = ManifestClients.None;
    public IReadOnlyList<string> Authors { get; init; } = [];
    public string Description { get; init; } = "";
    public string? License { get; init; }
    public string? Url { get; init; }
    public IReadOnlyList<ManifestDependency> Dependencies { get; init; } = [];
    public IReadOnlyList<string> LoadBefore { get; init; } = [];
    public IReadOnlyList<string> LoadAfter { get; init; } = [];
    public IReadOnlyList<ManifestIncompatibility> Incompatible { get; init; } = [];
    public IReadOnlyList<string> Features { get; init; } = [];
    public IReadOnlyList<string> Exports { get; init; } = [];
    /// <summary><c>"advanced": true</c> or <c>"native": true</c> (its newer name, since 0.2.0-dev.32): the mod uses the Native
    /// tier (hooks, symbols, raw memory; docs/kiln/modding/tiers.md).</summary>
    public bool Advanced { get; init; }

    /// <summary><c>"steamMessages": true</c>: the mod talks to Steam users directly (its own Steam peer message leases,
    /// Kiln.Network's SteamMessages). The host admits the mod's native owner to kiln.net's leases when it makes it.</summary>
    public bool SteamMessages { get; init; }

    /// <summary><c>"views"</c> (0.2.0-dev.32): <c>"advanced"</c> when the mod reads only advanced registry views, so the start
    /// skips preparing the registry's values for it (RegistryHost's order says <c>"views": "advanced"</c>).</summary>
    public ManifestViews Views { get; init; }

    /// <summary><c>"boot"</c>: the mod's Mod.OnBoot runs before the game is entered (chapter 08).</summary>
    public ManifestBoot Boot { get; init; }
    public ManifestTests? Tests { get; init; }

    /// <summary>The Kiln build the mod was compiled against (<c>"kilnBuild"</c>, written by Kiln.Sdk); null when unknown.</summary>
    public KilnBuild? BuiltWith { get; init; }

    /// <summary><c>"built"</c> (0.2.0-dev.32.17): the UTC time Kiln.Sdk built the mod (<c>2026-12-01T08:25:00Z</c>); null when
    /// absent or not a UTC time (a warning says so). Artifact metadata only: it does not declare game compatibility
    /// or decide whether the mod loads.</summary>
    public string? Built { get; init; }

    /// <summary><c>"gate"</c> as written: 0 or 1, the Gate's generation of the mod (Kiln.Sdk writes 1 for every build with the
    /// Gate's SDK; an author may write it). Null when absent or not 0 or 1 (a warning says so). The mod's generation is
    /// GateGeneration.Of, which also reads <c>kilnBuild.api</c> and a data-only mod's apiVersion.</summary>
    public int? Gate { get; init; }

    /// <summary>The component types the mod writes through kiln.world's tracked path (<c>"writes"</c>: short names such as
    /// <c>Fuel</c>; Kiln.Sdk adds the types the mod's code passes to <c>World.Write</c> and <c>World.Update</c>). The
    /// native world service reads the list when the server starts and gives its write program access to them.</summary>
    public IReadOnlyList<string> Writes { get; init; } = [];

    /// <summary>Why <c>"writes"</c> was not read (it is then empty and the mod's tracked writes are refused); null when it was
    /// read or absent. The mod loads either way, with a warning.</summary>
    public string? WritesError { get; init; }

    /// <summary>Where the author publishes new versions (<c>"updates"</c>); null when absent or not readable (a warning
    /// says why). Read and kept for the tools outside the game; the mod loads the same with or without it.</summary>
    public ManifestUpdates? Updates { get; init; }

    /// <summary><c>"icon"</c> as written: the mod's icon, a PNG path relative to the mod folder (<c>icon.png</c>,
    /// <c>icons/mod.png</c>; <see cref="ParseIcon"/>). Null when absent or not readable (a warning says why): the menus and
    /// the launcher then show the default emblem of the mod's engine. Never decides whether the mod loads.</summary>
    public string? Icon { get; init; }

    /// <summary><c>"joinEffects"</c> (0.2.0-dev.32.27): what the mod says it changes when players join (<see cref="ParseJoinEffects"/>).
    /// Null when absent or not readable (a warning says why). Never decides whether the mod loads.</summary>
    public ManifestJoinEffects? JoinEffects { get; init; }

    /// <summary><c>"changelog"</c> (since 0.2.0-dev.32.28): the mod's own notes per version, newest first, at most
    /// <see cref="MaxChangelogEntries"/> entries (<see cref="ParseChangelog"/>). Empty when absent or not readable (a warning
    /// says why). Never decides whether the mod loads.</summary>
    public IReadOnlyList<ManifestChangelogEntry> Changelog { get; init; } = [];

    /// <summary>Non-fatal findings (unknown keys, odd values).</summary>
    public IReadOnlyList<string> Warnings { get; init; } = [];

    public static Manifest Read(string directory) => Parse(File.ReadAllText(Path.Combine(directory, FileName)));

    /// <summary>Parses and validates a manifest; throws <see cref="InvalidDataException"/> naming the bad field.</summary>
    public static Manifest Parse(string json)
    {
        JsonDocument doc;
        try
        {
            doc = JsonDocument.Parse(json, new JsonDocumentOptions
            {
                CommentHandling = JsonCommentHandling.Skip,
                AllowTrailingCommas = true,
            });
        }
        catch (JsonException e)
        {
            throw new InvalidDataException($"{FileName}: not valid JSON ({e.Message})");
        }
        using (doc)
        {
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) throw Bad("the file must contain one JSON object");
            var warnings = new List<string>();
            foreach (var p in root.EnumerateObject())
                if (!Known.Contains(p.Name))
                    warnings.Add($"unknown key '{p.Name}' (ignored)");

            var id = Str(root, "id") ?? throw Bad("'id' is required");
            if (!IdPattern.IsMatch(id)) throw Bad($"id '{id}' must match {IdPattern}");
            if (Reserved.Contains(id)) throw Bad($"id '{id}' is reserved");
            if (id.StartsWith(NativeNamespacePrefix, StringComparison.Ordinal))
                throw Bad($"id '{id}' is reserved: an id that starts with \"{NativeNamespacePrefix}\" is a native owner's mod-values namespace");

            var version = Str(root, "version") ?? throw Bad("'version' is required");
            if (!SemVersion.TryParse(version, out var parsed))
                throw Bad($"version '{version}' is not a semantic version (e.g. 1.2.0)");

            var api = Str(root, "apiVersion") ?? throw Bad("'apiVersion' is required (the Kiln API version the mod was built for, e.g. \"0.2\")");
            VersionRange apiRange;
            if (SemVersion.TryParse(api, out var apiMin)) apiRange = VersionRange.AtLeastSameMajor(apiMin);
            else if (!VersionRange.TryParse(api, out apiRange, out var apiError)) throw Bad($"apiVersion: {apiError}");

            var entry = Str(root, "entryAssembly");  // none: a mod of data only
            if (entry is not null && !IsDllName(entry)) throw Bad($"entryAssembly '{entry}' must be a .dll file name in the mod folder");

            var side = (Str(root, "side") ?? "server") switch
            {
                "server" => ManifestSide.Server,
                "client" => ManifestSide.Client,
                "both" => ManifestSide.Both,
                var s => throw Bad($"side '{s}' must be server, client or both"),
            };

            var clients = Str(root, "clients") switch
            {
                null => DefaultClients(side),
                "none" => ManifestClients.None,
                "kiln" => ManifestClients.Kiln,
                "mod" => ManifestClients.Mod,
                var c => throw Bad($"clients '{c}' must be none, kiln or mod"),
            };

            var authors = Strings(root, "authors", allowSingle: true);
            if (authors.Count == 0 && Str(root, "author") is { } author) authors = [author];

            var deps = ParseDependencies(root, id);
            var exports = Strings(root, "exports");
            foreach (var x in exports)
                if (!IsDllName(x))
                    throw Bad($"exports: '{x}' must be a .dll file name in the mod folder");

            // As kiln.world reads it at boot (boot_programs.h parse_boot_writes). A list it cannot take never costs the
            // mod its loading: before tracked writes "writes" was a key nobody read, and a mod that loaded then loads now.
            var (writes, writesError) = ParseWrites(root);
            if (writesError is not null)
                warnings.Add($"\"writes\" is not read, so this mod's tracked writes are refused (the mod loads): {writesError}");

            var loadBefore = Ids(root, "loadBefore");
            var loadAfter = Ids(root, "loadAfter");
            if (loadBefore.Contains(id) || loadAfter.Contains(id)) throw Bad("loadBefore/loadAfter must not name the mod itself");
            foreach (var x in loadBefore.Intersect(loadAfter))
                throw Bad($"'{x}' is in both loadBefore and loadAfter");

            // never a reason to refuse a mod: a stamp Kiln can't read is ignored
            KilnBuild? builtWith = null;
            if (root.TryGetProperty("kilnBuild", out var kb) && kb.ValueKind != JsonValueKind.Null)
            {
                if (kb.ValueKind == JsonValueKind.Object && kb.TryGetProperty("version", out var kv) && kv.ValueKind == JsonValueKind.String)
                    builtWith = KilnBuild.From(kv.GetString(), kb.TryGetProperty("created", out var kc) && kc.ValueKind == JsonValueKind.String ? kc.GetString() : null);
                if (builtWith == null) warnings.Add("kilnBuild must be {\"version\": \"<semver>+<build>\", \"created\": \"<UTC time>\"} (ignored)");
                // the Gate: the mod API the mod compiled against (Kiln.Sdk since 0.2.0-dev.32 round 3); one that is not a version is left out
                else if (kb.TryGetProperty("api", out var ka) && ka.ValueKind != JsonValueKind.Null)
                {
                    if (ka.ValueKind == JsonValueKind.String && SemVersion.TryParse(ka.GetString()!.Trim(), out _)) builtWith = builtWith with { Api = ka.GetString()!.Trim() };
                    else warnings.Add("kilnBuild.api must be the mod API version the mod compiled against, e.g. \"0.2.29\" (ignored)");
                }
            }
            // "built" (0.2.0-dev.32.17): when Kiln.Sdk built the mod, never a reason to refuse a mod
            string? built = null;
            if (root.TryGetProperty("built", out var bu) && bu.ValueKind != JsonValueKind.Null)
            {
                var t = bu.ValueKind == JsonValueKind.String ? bu.GetString()!.Trim() : null;
                if (t is not null && BuiltTime.IsMatch(t) && DateTime.TryParseExact(t, "yyyy-MM-dd'T'HH:mm:ss'Z'",
                    System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.None, out _)) built = t;
                else warnings.Add(BuiltWarning);
            }
            // the Gate (0.2.0-dev.32 round 3): "gate": 0 or 1, never a reason to refuse a mod
            int? gate = null;
            if (root.TryGetProperty("gate", out var gt) && gt.ValueKind != JsonValueKind.Null)
            {
                if (gt.ValueKind == JsonValueKind.Number && gt.TryGetInt32(out var g) && g is 0 or 1) gate = g;
                else warnings.Add("gate must be 0 (built before the Gate) or 1 (built for it) (ignored)");
            }

            // "native" (since 0.2.0-dev.32) is the newer name of "advanced": hooks, symbols and raw memory, the Native tier of
            // docs/kiln/modding/tiers.md. Either opts in; both must agree.
            bool? Flag(string key) => root.TryGetProperty(key, out var f)
                ? f.ValueKind switch { JsonValueKind.True => true, JsonValueKind.False => false, _ => throw Bad($"{key} must be true or false") }
                : null;
            var advancedKey = Flag("advanced");
            var nativeKey = Flag("native");
            if (advancedKey is { } a && nativeKey is { } n && a != n)
                throw Bad("advanced and native are one setting (native is its newer name): give one of them, or both the same");
            var advanced = nativeKey ?? advancedKey ?? false;

            var steamMessages = false;
            if (root.TryGetProperty("steamMessages", out var sm))
                steamMessages = sm.ValueKind switch
                {
                    JsonValueKind.True => true,
                    JsonValueKind.False => false,
                    _ => throw Bad("steamMessages must be true or false"),
                };

            var views = Str(root, "views") switch
            {
                null => ManifestViews.Prepare,
                "prepare" => ManifestViews.Prepare,
                "advanced" => ManifestViews.Advanced,
                var v => throw Bad($"views '{v}' must be prepare or advanced"),
            };

            // "boot": the mod's Mod.OnBoot runs before the game is entered (chapter 08); "required": a failure of its boot content stops the
            // start, true: it drops only that mod's boot contribution
            var boot = ManifestBoot.None;
            if (root.TryGetProperty("boot", out var bt))
                boot = bt.ValueKind switch
                {
                    JsonValueKind.True => ManifestBoot.Optional,
                    JsonValueKind.False => ManifestBoot.None,
                    JsonValueKind.String when bt.GetString() == "required" => ManifestBoot.Required,
                    _ => throw Bad("boot must be true, false or \"required\""),
                };
            // never a reason to refuse a mod either: before update checks "updates" was a key nobody read
            var (updates, updatesError) = ParseUpdates(root);
            if (updatesError is not null)
                warnings.Add($"\"updates\" is not read, so Kiln cannot look for new versions of this mod (the mod loads): {updatesError}");
            // nor is "icon": a mod without a readable one shows its engine's default emblem
            var (icon, iconError) = ParseIcon(root);
            if (iconError is not null)
                warnings.Add(IconWarning(iconError));

            // nor is "joinEffects": what the mod says it changes when players join is read by the launcher's asks only
            var (joinEffects, joinWarnings) = ParseJoinEffects(root);
            warnings.AddRange(joinWarnings);

            // nor is "changelog": a mod whose notes Kiln can't read just has no What's new
            var (changelog, changelogWarnings) = ParseChangelog(root, parsed);
            warnings.AddRange(changelogWarnings);

            return new Manifest
            {
                Id = id,
                Boot = boot,
                Name = Str(root, "name") ?? id,
                Version = version,
                ParsedVersion = parsed,
                ApiVersion = api,
                ApiRange = apiRange,
                EntryAssembly = entry ?? "",
                EntryType = Str(root, "entryType"),
                Side = side,
                Clients = clients,
                Authors = authors,
                Description = Str(root, "description") ?? "",
                License = Str(root, "license"),
                Url = Str(root, "url"),
                Dependencies = deps,
                LoadBefore = loadBefore,
                LoadAfter = loadAfter,
                Incompatible = ParseIncompatible(root, id),
                Features = Strings(root, "features"),
                Exports = exports,
                Advanced = advanced,
                SteamMessages = steamMessages,
                Views = views,
                Tests = ParseTests(root),
                BuiltWith = builtWith,
                Built = built,
                Gate = gate,
                Writes = writes,
                WritesError = writesError,
                Updates = updates,
                Icon = icon,
                JoinEffects = joinEffects,
                Changelog = changelog,
                Warnings = warnings,
            };
        }
    }

    private static InvalidDataException Bad(string message) => new($"{FileName}: {message}");

    /// <summary>A server mod works with vanilla clients; a mod that runs on clients is needed there.</summary>
    public static ManifestClients DefaultClients(ManifestSide side) => side == ManifestSide.Server ? ManifestClients.None : ManifestClients.Mod;

    /// <summary>The manifest spelling of <paramref name="clients"/>: none, kiln or mod.</summary>
    public static string ClientsName(ManifestClients clients) => clients switch
    {
        ManifestClients.Kiln => "kiln",
        ManifestClients.Mod => "mod",
        _ => "none",
    };

    private static bool IsDllName(string s) =>
        s.EndsWith(".dll", StringComparison.OrdinalIgnoreCase) && s.Length > 4 && s.IndexOfAny(['/', '\\', ':']) < 0 && s != "..";

    private static string? Str(JsonElement root, string key)
    {
        if (!root.TryGetProperty(key, out var v) || v.ValueKind == JsonValueKind.Null) return null;
        if (v.ValueKind != JsonValueKind.String) throw Bad($"'{key}' must be a string");
        return v.GetString();
    }

    /// <summary>"writes": a list (null is none), at most 64 entries as written, each a component's short name; a repeated
    /// name is then read once. Anything else: no names and the reason (the same rule and order as boot_programs.h
    /// parse_boot_writes; native/services/world/tests/parity.json holds the cases both are tested on).</summary>
    internal static (IReadOnlyList<string> Writes, string? Error) ParseWrites(JsonElement root)
    {
        if (!root.TryGetProperty("writes", out var v)) return ([], null);
        if (v.ValueKind != JsonValueKind.Array) return ([], $"it must be a list of at most {MaxWrites} component names, not {v.ValueKind.ToString().ToLowerInvariant()}");
        if (v.GetArrayLength() > MaxWrites) return ([], $"it lists {v.GetArrayLength()} entries; {MaxWrites} at most (a repeated name counts each time)");
        var names = new List<string>();
        foreach (var e in v.EnumerateArray())
        {
            string? name = null;
            if (e.ValueKind == JsonValueKind.String)
            {
                try
                {
                    name = e.GetString();
                }
                catch (InvalidOperationException)
                {
                    // an escape that is no text (half a surrogate pair, "\uD800"): the parser took it, the decoder does not
                }
            }
            if (name is null || !ComponentName.IsMatch(name))
                return ([], $"'{(name ?? e.GetRawText()).ReplaceLineEndings("\\n")}' is not a component's short name (letters, digits and _, such as Fuel or CurrentTransform)");
            names.Add(name);
        }
        return ([.. names.Distinct(StringComparer.Ordinal)], null);
    }

    /// <summary>The longest <c>"icon"</c> path, in characters.</summary>
    public const int MaxIconPath = 200;

    /// <summary>The warning for an <c>"icon"</c> that is not read.</summary>
    internal static string IconWarning(string why) =>
        $"\"icon\" is not read, so Kiln shows the default emblem for this mod (the mod loads): {why}";

    /// <summary>"icon": a PNG in the mod folder, written relative to it with '/' between folders (<c>icon.png</c>,
    /// <c>icons/mod.png</c>). Each name starts with a letter, digit, '_' or '-' and holds only those and '.' (so no '..',
    /// no hidden file, no drive or root), at most <see cref="MaxIconPath"/> characters, ending in .png. Absent or null:
    /// no icon and no finding. Anything else: no icon and the reason (the same rules, order and texts as
    /// kiln_manage::manifest::parse_icon; schema/fixtures/manifest/icon-*.json holds the cases both readers are tested on).
    /// Whether the file is there and is a 256 x 256 PNG is for kiln lint and the readers of the file (ModIcons).</summary>
    internal static (string? Icon, string? Error) ParseIcon(JsonElement root)
    {
        if (!root.TryGetProperty("icon", out var v) || v.ValueKind == JsonValueKind.Null) return (null, null);
        if (v.ValueKind != JsonValueKind.String) return (null, "it must be a string, the path of a PNG in the mod folder");
        string? path;
        try
        {
            path = v.GetString();
        }
        catch (InvalidOperationException)
        {
            path = null;  // half a surrogate pair: no path
        }
        if (path is null) return (null, "it is not text");
        return IsIconPath(path, out var why) ? (path, null) : (null, why);
    }

    /// <summary>The rule of <see cref="ParseIcon"/> over one path; <paramref name="why"/> says what is wrong.</summary>
    internal static bool IsIconPath(string path, out string why)
    {
        why = "";
        if (path.Length == 0 || path.Length > MaxIconPath)
        {
            why = $"it must be 1 to {MaxIconPath} characters";
            return false;
        }
        foreach (var name in path.Split('/'))
        {
            var ok = name.Length > 0 && (char.IsAsciiLetterOrDigit(name[0]) || name[0] is '_' or '-');
            foreach (var c in name)
                ok &= char.IsAsciiLetterOrDigit(c) || c is '.' or '_' or '-';
            if (!ok)
            {
                why = $"'{path}' is not a path in the mod folder such as icon.png or icons/mod.png ('/' between names of letters, digits, '.', '_' and '-'; no name starts with '.')";
                return false;
            }
        }
        if (!path.EndsWith(".png", StringComparison.OrdinalIgnoreCase))
        {
            why = $"'{path}' must name a .png file";
            return false;
        }
        return true;
    }

    /// <summary>What <c>"joinEffects"."changes"</c> may name: <c>characters</c> (it changes the characters of players who join) and
    /// <c>world</c> (it changes the world when players join). A code this Kiln does not know is left out with a warning.</summary>
    internal static readonly string[] JoinEffectCodes = ["characters", "world"];

    /// <summary>The longest text of <c>"joinEffects"."description"</c>, in characters (UTF-16 units).</summary>
    public const int MaxJoinText = 1000;

    /// <summary>The most languages <c>"joinEffects"."description"</c> may hold.</summary>
    public const int MaxJoinLanguages = 40;

    /// <summary>The warning for a <c>"joinEffects"</c> that is not read (kiln_manage's manifest.rs has the same text).</summary>
    internal static string JoinEffectsWarning(string why) =>
        $"\"joinEffects\" is not read, so Kiln does not know this mod changes anything when players join (the mod loads): {why}";

    /// <summary>The warning for a <c>"joinEffects"."changes"</c> that names a code this Kiln does not know (the others are read).</summary>
    internal const string JoinCodeWarning = "\"joinEffects\".\"changes\" has a value that is not one of characters, world (ignored)";

    /// <summary>The warning for a <c>"joinEffects"."description"</c> that is not read (the mod still declares what it changes).</summary>
    internal const string JoinDescriptionWarning = "\"joinEffects\".\"description\" is not read, so Kiln says only that the mod changes something when players join (the mod loads): it must be a text of 1 to 1000 characters with no control or text-direction characters, or an object of language tag (en, de, pt-BR) to such a text with an \"en\" text";

    /// <summary>A language tag of <c>"joinEffects"."description"</c>: 2 or 3 letters, then <c>-</c> and 2 to 8 letters or digits, repeated.</summary>
    internal static bool IsLanguageTag(string tag)
    {
        var parts = tag.Split('-');
        if (parts[0].Length is < 2 or > 3 || !parts[0].All(char.IsAsciiLetter)) return false;
        return parts.Skip(1).All(p => p.Length is >= 2 and <= 8 && p.All(char.IsAsciiLetterOrDigit));
    }

    /// <summary>A character <c>"joinEffects"."description"</c> may not hold (kiln_manage's manifest.rs is_join_text_bad has the same
    /// set): a control character other than tab and line breaks, a text-direction embedding, override or isolate (U+202A-202E,
    /// U+2066-2069: they would turn the launcher's own words around them), and U+FFFD (where the file's text is broken).</summary>
    internal static bool IsJoinTextBad(char c) =>
        c is (>= '\u0000' and <= '\u0008') or '\u000B' or '\u000C' or (>= '\u000E' and <= '\u001F') or (>= '\u007F' and <= '\u009F')
            or (>= '\u202A' and <= '\u202E') or (>= '\u2066' and <= '\u2069') or '\uFFFD';

    private static bool JoinTextOk(string s) =>
        !s.All(c => c is ' ' or '\t' or '\r' or '\n') && s.Length <= MaxJoinText && !s.Any(IsJoinTextBad);

    private static string? TextOf(JsonElement e)
    {
        if (e.ValueKind != JsonValueKind.String) return null;
        try
        {
            return e.GetString();
        }
        catch (InvalidOperationException)
        {
            return null;  // an escape that is no text (half a surrogate pair)
        }
    }

    /// <summary>"joinEffects": an object whose <c>changes</c> list names at least one known code, and optionally a
    /// <c>description</c>: a text (the English one) or an object of language tag to text with an <c>en</c>, read whole or not at
    /// all. Absent or null: none and no finding. Anything else that is not read: none and the warning (the same rules, order and
    /// texts as kiln_manage::manifest::parse_join_effects; schema/fixtures/manifest/join-effects-*.json holds the cases both
    /// readers are tested on). Never a reason to refuse a mod.</summary>
    internal static (ManifestJoinEffects? JoinEffects, List<string> Warnings) ParseJoinEffects(JsonElement root)
    {
        if (!root.TryGetProperty("joinEffects", out var v) || v.ValueKind == JsonValueKind.Null) return (null, []);
        if (v.ValueKind != JsonValueKind.Object)
            return (null, [JoinEffectsWarning("it must be an object such as {\"changes\": [\"characters\"], \"description\": \"what it does\"}")]);
        var changes = new List<string>();
        var unknown = false;
        if (v.TryGetProperty("changes", out var list) && list.ValueKind == JsonValueKind.Array)
            foreach (var e in list.EnumerateArray())
            {
                var code = TextOf(e);
                if (code is null || Array.IndexOf(JoinEffectCodes, code) < 0) unknown = true;
                else if (!changes.Contains(code)) changes.Add(code);
            }
        if (changes.Count == 0) return (null, [JoinEffectsWarning("\"changes\" must be a list with at least one of characters, world")]);
        var warnings = new List<string>();
        if (unknown) warnings.Add(JoinCodeWarning);
        var description = new SortedDictionary<string, string>(StringComparer.Ordinal);
        if (v.TryGetProperty("description", out var d) && d.ValueKind != JsonValueKind.Null && !ParseJoinDescription(d, description))
        {
            description.Clear();
            warnings.Add(JoinDescriptionWarning);
        }
        return (new ManifestJoinEffects(changes, description), warnings);
    }

    private static bool ParseJoinDescription(JsonElement d, SortedDictionary<string, string> into)
    {
        if (d.ValueKind == JsonValueKind.String)
        {
            if (TextOf(d) is not { } text || !JoinTextOk(text)) return false;
            into["en"] = text;
            return true;
        }
        if (d.ValueKind != JsonValueKind.Object) return false;
        var count = 0;
        foreach (var p in d.EnumerateObject())
        {
            if (++count > MaxJoinLanguages) return false;
            string tag;
            try
            {
                tag = p.Name;
            }
            catch (InvalidOperationException)
            {
                return false;  // a name that is no text (half a surrogate pair): not a language tag
            }
            if (!IsLanguageTag(tag) || TextOf(p.Value) is not { } text || !JoinTextOk(text)) return false;
            into[tag] = text;
        }
        return into.ContainsKey("en");
    }

    /// <summary>The most entries <c>"changelog"</c> may hold (the newest are kept).</summary>
    public const int MaxChangelogEntries = 64;

    /// <summary>The most notes one <c>"changelog"</c> entry may hold.</summary>
    public const int MaxChangelogNotes = 30;

    /// <summary>The longest note of a <c>"changelog"</c> entry, in characters (UTF-16 units).</summary>
    public const int MaxChangelogNoteLength = 500;

    /// <summary>The most characters (UTF-16 units) all notes of all kept <c>"changelog"</c> entries may hold together.</summary>
    public const int MaxChangelogTotal = 32768;

    /// <summary>The warning for a <c>"changelog"</c> that is not read (kiln_manage's manifest.rs has the same text).</summary>
    internal static string ChangelogWarning(string why) =>
        $"\"changelog\" is not read, so Kiln shows no notes for this mod's updates (the mod loads): {why}";

    /// <summary>The warning for the <paramref name="n"/>th entry (1-based, as written) of <c>"changelog"</c> that is not read.</summary>
    internal static string ChangelogEntryWarning(int n, string why) =>
        $"\"changelog\" entry {n} is not read (the other entries are): {why}";

    /// <summary>The warning for a <c>"changelog"</c> over its limits: only the newest entries are read.</summary>
    internal const string ChangelogLimitWarning = "\"changelog\" has more than 64 entries or more than 32768 characters of notes: only the newest are read";

    /// <summary>A day as <c>"changelog"</c> entries hold it (ASCII digits only, as manifest.rs reads it).</summary>
    private static readonly Regex ChangelogDay = new(@"\A[0-9]{4}-[0-9]{2}-[0-9]{2}\z", RegexOptions.CultureInvariant);

    /// <summary>"changelog": a list of <c>{"version", "date", "notes"}</c> entries, the mod's own notes per version. Each element
    /// is checked in the order written and the first rule it breaks drops that element alone, with one warning (the others are
    /// still read); <paramref name="modVersion"/> is the manifest's own version, which no entry may exceed. The kept entries are
    /// sorted newest first and cut to <see cref="MaxChangelogEntries"/> entries and <see cref="MaxChangelogTotal"/> characters of
    /// notes (the newest stay). Absent or null: none and no finding. Anything that is not a list: none and the warning. The same
    /// rules, order and texts as kiln_manage::manifest::parse_changelog; schema/fixtures/manifest/changelog*.json holds the cases
    /// both readers are tested on. Never a reason to refuse a mod.</summary>
    internal static (IReadOnlyList<ManifestChangelogEntry> Changelog, List<string> Warnings) ParseChangelog(JsonElement root, SemVersion modVersion)
    {
        if (!root.TryGetProperty("changelog", out var v) || v.ValueKind == JsonValueKind.Null) return ([], []);
        if (v.ValueKind != JsonValueKind.Array)
            return ([], [ChangelogWarning("it must be a list of entries such as {\"version\": \"1.2.0\", \"notes\": [\"what changed\"]}")]);
        var warnings = new List<string>();
        var kept = new List<(SemVersion Version, ManifestChangelogEntry Entry)>();
        var n = 0;
        foreach (var e in v.EnumerateArray())
        {
            n++;
            var why = ChangelogEntry(e, modVersion, kept, out var version, out var entry);
            if (why is not null) warnings.Add(ChangelogEntryWarning(n, why));
            else kept.Add((version, entry!));
        }
        kept.Sort((a, b) => b.Version.CompareTo(a.Version));
        var result = new List<ManifestChangelogEntry>();
        var total = 0;
        foreach (var (_, entry) in kept)
        {
            var size = entry.Notes.Sum(note => note.Length);
            if (result.Count >= MaxChangelogEntries || total + size > MaxChangelogTotal)
            {
                warnings.Add(ChangelogLimitWarning);
                break;
            }
            result.Add(entry);
            total += size;
        }
        return (result, warnings);
    }

    /// <summary>One element of <c>"changelog"</c>: null and the entry when it is read, else the first rule it breaks.</summary>
    private static string? ChangelogEntry(JsonElement e, SemVersion modVersion, List<(SemVersion Version, ManifestChangelogEntry Entry)> kept,
        out SemVersion version, out ManifestChangelogEntry? entry)
    {
        version = default;
        entry = null;
        if (e.ValueKind != JsonValueKind.Object) return "it must be an object with \"version\" and \"notes\"";
        if (!e.TryGetProperty("version", out var vv) || TextOf(vv) is not { } text || !SemVersion.TryParse(text, out version))
            return "'version' must be a semantic version such as 1.2.0";
        if (version > modVersion) return $"'version' {version} is newer than the mod's version {modVersion}";
        string? date = null;
        if (e.TryGetProperty("date", out var dv) && dv.ValueKind != JsonValueKind.Null)
        {
            date = TextOf(dv);
            if (date is null || !ChangelogDay.IsMatch(date)
                || !DateTime.TryParseExact(date, "yyyy-MM-dd", System.Globalization.CultureInfo.InvariantCulture, System.Globalization.DateTimeStyles.None, out _))
                return "'date' must be a day such as 2026-12-07";
        }
        var notes = new List<string>();
        if (!e.TryGetProperty("notes", out var nv) || nv.ValueKind != JsonValueKind.Array || nv.GetArrayLength() is 0 or > MaxChangelogNotes)
            return ChangelogNotesRule;
        foreach (var item in nv.EnumerateArray())
        {
            if (TextOf(item) is not { } note || !ChangelogNoteOk(note)) return ChangelogNotesRule;
            notes.Add(note);
        }
        var read = version;
        if (kept.Any(k => k.Version.CompareTo(read) == 0)) return $"'version' {version} is listed twice";
        entry = new ManifestChangelogEntry(version.ToString(), date, notes);
        return null;
    }

    private const string ChangelogNotesRule = "'notes' must be a list of 1 to 30 texts of 1 to 500 characters with no control or text-direction characters";

    private static bool ChangelogNoteOk(string s) =>
        !s.All(c => c is ' ' or '\t' or '\r' or '\n') && s.Length <= MaxChangelogNoteLength && !s.Any(IsJoinTextBad);

    /// <summary>"updates": a tagged union by <c>provider</c>, each provider with its own closed set of properties. Absent
    /// or null: no source and no finding. A value that breaks a rule: no source and the reason (the same rules, order
    /// and texts as kiln_manage::manifest::parse_updates; schema/fixtures/manifest/updates-*.json holds the cases both
    /// readers are tested on).</summary>
    internal static (ManifestUpdates? Updates, string? Error) ParseUpdates(JsonElement root)
    {
        if (!root.TryGetProperty("updates", out var v) || v.ValueKind == JsonValueKind.Null) return (null, null);
        if (v.ValueKind != JsonValueKind.Object) return (null, "it must be an object");
        JsonElement? Present(string key) => v.TryGetProperty(key, out var x) && x.ValueKind != JsonValueKind.Null ? x : null;
        static string? Text(JsonElement? e)
        {
            if (e is not { ValueKind: JsonValueKind.String } s) return null;
            try
            {
                return s.GetString();
            }
            catch (InvalidOperationException)
            {
                return null;  // an escape that is no text (half a surrogate pair)
            }
        }
        string? Only(string provider, params string[] known)
        {
            foreach (var p in v.EnumerateObject())
                if (Array.IndexOf(known, p.Name) < 0)
                    return $"'{p.Name}' is not a property of provider {provider}";
            return null;
        }

        if (Text(Present("provider")) is not { } provider) return (null, "'provider' must be github or nexus");
        switch (provider)
        {
            case "github":
            {
                if (Only(provider, "provider", "repository", "tagPattern", "asset", "channel") is { } extra) return (null, extra);
                if (Text(Present("repository")) is not { } repository || !IsRepository(repository)) return (null, "'repository' must be owner/repo");
                var tagPattern = "v{version}";
                if (Present("tagPattern") is { } tp)
                {
                    if (Text(tp) is not { } t || !IsTagPattern(t)) return (null, "'tagPattern' must hold {version} exactly once, such as v{version}");
                    tagPattern = t;
                }
                string? asset = null;
                if (Present("asset") is { } ap)
                {
                    if (Text(ap) is not { } a || !IsAssetTemplate(a)) return (null, "'asset' must be a file name with {version} at most once, such as my-mod-{version}.zip");
                    asset = a;
                }
                var channel = "stable";
                if (Present("channel") is { } cp)
                {
                    if (Text(cp) is not ("stable" or "prerelease")) return (null, "'channel' must be stable or prerelease");
                    channel = Text(cp)!;
                }
                return (new ManifestUpdates(provider) { Repository = repository, TagPattern = tagPattern, Asset = asset, Channel = channel }, null);
            }
            case "nexus":
            {
                if (Only(provider, "provider", "gameId", "modId", "fileChainId") is { } extra) return (null, extra);
                if (Present("gameId") is not { ValueKind: JsonValueKind.Number } game || game.GetRawText() != "5811")
                    return (null, "'gameId' must be 5811 (Enshrouded on Nexus Mods)");
                if (Present("modId") is not { ValueKind: JsonValueKind.Number } mod || !IsSmallPositive(mod.GetRawText()))
                    return (null, "'modId' must be the number of the mod's page on Nexus Mods");
                if (Text(Present("fileChainId")) is not { Length: >= 1 and <= 32 } chain || !chain.All(c => char.IsAsciiLetterOrDigit(c) || c is '_' or '-'))
                    return (null, "'fileChainId' must be the id of the file on Nexus Mods (the file, not one version of it)");
                return (new ManifestUpdates(provider) { GameId = 5811, ModId = long.Parse(mod.GetRawText(), System.Globalization.CultureInfo.InvariantCulture), FileChainId = chain }, null);
            }
            default:
                return (null, $"provider '{provider}' is not known to this Kiln (github, nexus)");
        }
    }

    /// <summary>A number token that is a whole number from 1 to 999999999: no sign, fraction, exponent or leading zero.</summary>
    private static bool IsSmallPositive(string token) =>
        token.Length is >= 1 and <= 9 && token[0] != '0' && token.All(char.IsAsciiDigit);

    /// <summary><c>owner/repo</c>: two segments of 1 to 100 characters <c>A-Z a-z 0-9 _ . -</c>, neither <c>.</c> nor <c>..</c>
    /// (kiln_manage::publish::config::is_repository).</summary>
    internal static bool IsRepository(string s)
    {
        static bool Segment(string p) =>
            p.Length is >= 1 and <= 100 && p != "." && p != ".." && p.All(c => char.IsAsciiLetterOrDigit(c) || c is '_' or '.' or '-');
        var slash = s.IndexOf('/');
        return slash >= 0 && Segment(s[..slash]) && Segment(s[(slash + 1)..]);
    }

    private const string VersionPlaceholder = "{version}";

    /// <summary>A tag pattern: <c>{version}</c> exactly once; before and after it at most 64 characters of
    /// <c>A-Z a-z 0-9 . _ / -</c>; no other brace, no <c>..</c>, no leading slash, no <c>//</c>, no slash at the end
    /// (kiln_manage::publish::config::is_tag_pattern).</summary>
    internal static bool IsTagPattern(string s)
    {
        var at = s.IndexOf(VersionPlaceholder, StringComparison.Ordinal);
        if (at < 0) return false;
        static bool Part(string p) => p.Length <= 64 && p.All(c => char.IsAsciiLetterOrDigit(c) || c is '.' or '_' or '/' or '-');
        var (pre, post) = (s[..at], s[(at + VersionPlaceholder.Length)..]);
        return Part(pre) && Part(post) && !s.Contains("..", StringComparison.Ordinal) && !s.StartsWith('/')
            && !s.Contains("//", StringComparison.Ordinal) && !post.EndsWith('/');
    }

    /// <summary>An asset name template: 1 to 200 characters of <c>A-Z a-z 0-9 . _ -</c> with <c>{version}</c> at most once;
    /// no other brace, no <c>..</c>, not <c>.</c> (kiln_manage::manifest::is_asset_template).</summary>
    internal static bool IsAssetTemplate(string s)
    {
        var at = s.IndexOf(VersionPlaceholder, StringComparison.Ordinal);
        var (pre, post) = at < 0 ? (s, "") : (s[..at], s[(at + VersionPlaceholder.Length)..]);
        static bool Part(string p) => p.All(c => char.IsAsciiLetterOrDigit(c) || c is '.' or '_' or '-');
        return s.Length is >= 1 and <= 200 && s != "." && !s.Contains("..", StringComparison.Ordinal) && Part(pre) && Part(post);
    }

    private static List<string> Strings(JsonElement root, string key, bool allowSingle = false)
    {
        if (!root.TryGetProperty(key, out var v) || v.ValueKind == JsonValueKind.Null) return [];
        if (allowSingle && v.ValueKind == JsonValueKind.String) return [v.GetString()!];
        if (v.ValueKind != JsonValueKind.Array) throw Bad($"'{key}' must be an array of strings");
        var list = new List<string>();
        foreach (var e in v.EnumerateArray())
        {
            if (e.ValueKind != JsonValueKind.String || string.IsNullOrWhiteSpace(e.GetString()))
                throw Bad($"'{key}' must be an array of non-empty strings");
            list.Add(e.GetString()!);
        }
        return list;
    }

    private static List<string> Ids(JsonElement root, string key)
    {
        var ids = Strings(root, key);
        foreach (var x in ids)
            if (!IdPattern.IsMatch(x))
                throw Bad($"{key}: '{x}' is not a valid mod id");
        return ids;
    }

    private static VersionRange Range(string owner, string text)
    {
        if (!VersionRange.TryParse(text, out var range, out var error)) throw Bad($"{owner}: {error}");
        return range;
    }

    /// <summary><c>{"id": "range"}</c>, <c>{"id": {"version": "range", "optional": true}}</c>, or
    /// <c>[{"id": "...", "version": "...", "optional": false}]</c>.</summary>
    private static List<ManifestDependency> ParseDependencies(JsonElement root, string self)
    {
        var list = new List<ManifestDependency>();
        if (!root.TryGetProperty("dependencies", out var v) || v.ValueKind == JsonValueKind.Null) return list;
        void Add(string id, JsonElement spec)
        {
            if (id != KilnId && !IdPattern.IsMatch(id)) throw Bad($"dependencies: '{id}' is not a valid mod id");
            if (id == self) throw Bad("a mod cannot depend on itself");
            if (list.Exists(d => d.Id == id)) throw Bad($"dependencies: '{id}' is listed twice");
            string text;
            var optional = false;
            switch (spec.ValueKind)
            {
                case JsonValueKind.String:
                    text = spec.GetString()!;
                    break;
                case JsonValueKind.Object:
                    text = spec.TryGetProperty("version", out var ver) && ver.ValueKind == JsonValueKind.String ? ver.GetString()! : "*";
                    if (spec.TryGetProperty("optional", out var opt))
                        optional = opt.ValueKind == JsonValueKind.True ||
                                   (opt.ValueKind != JsonValueKind.False ? throw Bad($"dependencies.{id}.optional must be true or false") : false);
                    break;
                default:
                    throw Bad($"dependencies.{id} must be a version range string or an object");
            }
            list.Add(new ManifestDependency(id, text.Trim().Length == 0 ? "*" : text.Trim(), Range($"dependency '{id}'", text), optional));
        }
        switch (v.ValueKind)
        {
            case JsonValueKind.Object:
                foreach (var p in v.EnumerateObject()) Add(p.Name, p.Value);
                break;
            case JsonValueKind.Array:
                foreach (var e in v.EnumerateArray())
                {
                    if (e.ValueKind != JsonValueKind.Object || !e.TryGetProperty("id", out var idEl) || idEl.ValueKind != JsonValueKind.String)
                        throw Bad("dependencies: each entry needs a string 'id'");
                    Add(idEl.GetString()!, e);
                }
                break;
            default:
                throw Bad("dependencies must be an object (id -> range) or an array");
        }
        return list;
    }

    /// <summary><c>["id", ...]</c> (any version) or <c>{"id": "range"}</c>.</summary>
    private static List<ManifestIncompatibility> ParseIncompatible(JsonElement root, string self)
    {
        var list = new List<ManifestIncompatibility>();
        if (!root.TryGetProperty("incompatible", out var v) || v.ValueKind == JsonValueKind.Null) return list;
        void Add(string id, string text)
        {
            if (!IdPattern.IsMatch(id)) throw Bad($"incompatible: '{id}' is not a valid mod id");
            if (id == self) throw Bad("a mod cannot be incompatible with itself");
            list.Add(new ManifestIncompatibility(id, text, Range($"incompatible '{id}'", text)));
        }
        switch (v.ValueKind)
        {
            case JsonValueKind.Array:
                foreach (var e in v.EnumerateArray())
                    Add(e.ValueKind == JsonValueKind.String ? e.GetString()! : throw Bad("incompatible: entries must be mod ids"), "*");
                break;
            case JsonValueKind.Object:
                foreach (var p in v.EnumerateObject())
                    Add(p.Name, p.Value.ValueKind == JsonValueKind.String ? p.Value.GetString()! : throw Bad($"incompatible.{p.Name} must be a range"));
                break;
            default:
                throw Bad("incompatible must be an array of ids or an object (id -> range)");
        }
        return list;
    }

    private static ManifestTests? ParseTests(JsonElement root)
    {
        if (!root.TryGetProperty("tests", out var v) || v.ValueKind == JsonValueKind.Null) return null;
        if (v.ValueKind is JsonValueKind.True or JsonValueKind.False) return new ManifestTests(v.ValueKind == JsonValueKind.True, 0, null);
        if (v.ValueKind != JsonValueKind.Object) throw Bad("tests must be true/false or an object");
        var auto = v.TryGetProperty("autoRun", out var a) && a.ValueKind == JsonValueKind.True;
        var timeout = v.TryGetProperty("timeoutSeconds", out var t) && t.ValueKind == JsonValueKind.Number ? t.GetInt32() : 0;
        if (timeout < 0) throw Bad("tests.timeoutSeconds must be >= 0");
        var filter = v.TryGetProperty("filter", out var f) && f.ValueKind == JsonValueKind.String ? f.GetString() : null;
        return new ManifestTests(auto, timeout, filter);
    }
}
