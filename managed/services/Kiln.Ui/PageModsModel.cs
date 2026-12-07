// SPDX-License-Identifier: MIT
// The Kiln shell's Mods page without drawing (lane C2 of the in-game UI rebuild, 0.2.0-dev.32.2; DESIGN.md "Reading the
// screen", "Browsing a long library", "Information architecture"; plates 01, 12, 15; the mock's ui.js filterList / rows /
// modDetail and library.js). Tests use it; PageMods.cs and PageModsDetail.cs draw it.
//  - The library: every mod of ModCatalog's snapshot in the catalog's order (engines in ModCatalog.EngineOrder, then load
//    order / profile order / name), filtered by the search (every word in the name, the authors, the id or the engine), the
//    engine selector (All / Kiln / ShroudForge / EML / XHL / Other: the mod-icon emblem families, so a native DLL mod is a
//    Kiln one and EMF, SET, ... are Other) and the state tabs (All, On, Off, Error, Needs restart: one state per package).
//  - The selection is a mod (its ModManagerLogic.KeyOf), kept across a refresh of the catalog; a search or filter change
//    starts at the first match; a programmatic open ("engine:shroudforge;mod:<id>") selects its mod once a list has it.
//  - The range counter "12–19 of 46" (the scroll list's rows in view and the filtered count, list_scroll.h's range_text in
//    the player's language).
//  - A mod's detail: what the eyeline, title, byline, description, problem, installation pairs, actions and the ids / paths
//    shown on demand say for each kind of mod.
//  - What a mod's manifest says beyond the catalog (authors, description), read on a worker (ModAboutCache).
// Nothing here draws or touches ImGui; ModAboutCache reads files on a worker only.
using System.Collections.Concurrent;
using System.Text;
using System.Text.Json;

#pragma warning disable KILNX033 // the redesign's own use of its experimental surface (UiTone, ModIcons)

namespace Kiln;

/// <summary>The engine selector's choices, in its order.</summary>
internal enum ModsEngine
{
    All = 0,
    /// <summary>Kiln's own kinds: Kiln mods, native DLL mods, Kiln plugins (the flame emblem).</summary>
    Kiln = 1,
    ShroudForge = 2,
    Eml = 3,
    Xhl = 4,
    /// <summary>Every other engine (the compass rose emblem).</summary>
    Other = 5,
}

/// <summary>The state tabs, in their order. NO "Update": the launcher handles versions.</summary>
internal enum ModsStateTab
{
    All = 0,
    On = 1,
    Off = 2,
    Error = 3,
    NeedsRestart = 4,
}

/// <summary>A package's state in the player's words (DESIGN.md: On, Off, Error, Needs restart; and Not loaded, the
/// catalog's own word for a mod that is not switched off yet does not run this start: another side, a host that did not
/// start, an engine that stepped aside).</summary>
internal enum ModPackageState
{
    On = 0,
    Off = 1,
    Error = 2,
    NeedsRestart = 3,
    /// <summary>Not switched off, not running this start, nothing wrong (listed under the Off tab: it does not run).</summary>
    NotLoaded = 4,
}

/// <summary>What a mod's manifest says about it beyond the catalog: its authors (one line) and its description.</summary>
internal sealed record ModAbout(string Authors, string Description)
{
    public static readonly ModAbout None = new("", "");
}

/// <summary>The answers the library asks for each mod beyond the catalog (the page's live sources; tests give fakes).</summary>
internal interface IModsFacts
{
    /// <summary>Changes whenever an answer below may have changed (the library rebuilds its rows then).</summary>
    long Stamp { get; }

    /// <summary>A saved launch-time setting of the mod differs from the value running this session.</summary>
    bool NeedsRestart(CatalogMod m);

    /// <summary>The mod's authors and description; null while not read yet.</summary>
    ModAbout? About(CatalogMod m);

    /// <summary>kiln-sfi's do-not-save warning for the package this start, or null.</summary>
    SfiWarning? DoNotSave(CatalogMod m);
}

/// <summary>One row of the library: its mod and what the row shows (<paramref name="Version"/>: the manifest's version as
/// one plain bounded line).</summary>
internal sealed record ModsRow(CatalogMod Mod, string Key, ModPackageState State, string Title, string Subtitle, string Badge,
    UiTone Tone, SfiWarning? DoNotSave, string Version);

/// <summary>The Mods page's rules as plain functions.</summary>
internal static class ModsRules
{
    /// <summary>The engine selector's choice a catalog engine kind is listed under: its mod-icon emblem family.</summary>
    public static ModsEngine GroupOf(string engine) => ModIcons.EmblemOf(engine) switch
    {
        "kiln" => ModsEngine.Kiln,
        "shroudforge" => ModsEngine.ShroudForge,
        "eml" => ModsEngine.Eml,
        "xhl" => ModsEngine.Xhl,
        _ => ModsEngine.Other,
    };

    /// <summary>A package's state: failed or missing is Error; switched off is Off; not loaded this start is Not loaded, unless
    /// its own loader runs it (<see cref="OwnLoaderRuns"/>: On); loaded or waiting for its turn is On, or Needs restart when a
    /// saved launch-time setting waits for the next start.</summary>
    public static ModPackageState StateOf(CatalogMod m, bool needsRestart)
    {
        if (m.Missing || m.State == ModRunState.Failed) return ModPackageState.Error;
        if (m.State == ModRunState.Disabled) return ModPackageState.Off;
        if (m.State == ModRunState.NotLoaded && !OwnLoaderRuns(m)) return ModPackageState.NotLoaded;
        return needsRestart ? ModPackageState.NeedsRestart : ModPackageState.On;
    }

    /// <summary>A mod the catalog lists as not loaded because Kiln does not load it, while the loader it belongs to runs it
    /// this start: an XHL-Core plugin while XHL-Core started (ModCatalog.Xhl: "placed" / "found" with no help to act on,
    /// the "Requires XHL-Core" help otherwise), a ShroudForge mod while ShroudForge's own loader runs them (SfiCatalog's
    /// "external"). Kiln cannot confirm such a mod started; its detail says who runs it and where to look.</summary>
    public static bool OwnLoaderRuns(CatalogMod m) => m.State == ModRunState.NotLoaded && !m.Missing && m.Engine switch
    {
        "xhl" => m.Word is "placed" or "found" && m.Help is null,
        "shroudforge" => m.Word == "external",
        _ => false,
    };

    /// <summary>Whether a state is listed under a tab.</summary>
    public static bool InTab(ModPackageState s, ModsStateTab tab) => tab switch
    {
        ModsStateTab.On => s == ModPackageState.On,
        ModsStateTab.Off => s is ModPackageState.Off or ModPackageState.NotLoaded,
        ModsStateTab.Error => s == ModPackageState.Error,
        ModsStateTab.NeedsRestart => s == ModPackageState.NeedsRestart,
        _ => true,
    };

    /// <summary>Every search word is in the mod's name, its authors, its id or its engine's name (case does not matter).</summary>
    public static bool Matches(CatalogMod m, ModAbout? about, string search)
    {
        if (string.IsNullOrWhiteSpace(search)) return true;
        var text = SearchText(m, about);
        foreach (var word in search.Split(' ', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
            if (!text.Contains(word.ToLowerInvariant(), StringComparison.Ordinal)) return false;
        return true;
    }

    private static string SearchText(CatalogMod m, ModAbout? about)
    {
        var baseText = m.SearchText.Length > 0 ? m.SearchText : $"{m.Name} {m.Id} {ModCatalog.EngineName(m.Engine)}".ToLowerInvariant();
        return about is { Authors.Length: > 0 } a ? baseText + " " + a.Authors.ToLowerInvariant() : baseText;
    }

    /// <summary>The most of a name and of a version shown (characters; a longer one ends with "…").</summary>
    internal const int MaxName = 96, MaxVersion = 32;

    /// <summary>Text from a mod's manifest (a name, a version) as one plain line: control and direction characters out, line
    /// breaks and runs of white space as one space, at most <paramref name="max"/> characters (then "…").</summary>
    internal static string Line(string text, int max)
    {
        var line = ModAboutCache.Clean(text, false, max + 1);
        return line.Length <= max ? line : string.Concat(line.AsSpan(0, char.IsHighSurrogate(line[max - 1]) ? max - 1 : max).TrimEnd(), "…");
    }

    /// <summary>Words a mod gave (its menu entry's) as a button label of Kiln's: one plain bounded line in which "##" never
    /// starts ImGui's id part (the page appends its own id).</summary>
    internal static string ButtonWords(string words)
    {
        var text = Line(words, MaxName);
        while (text.Contains("##", StringComparison.Ordinal)) text = text.Replace("##", "# #", StringComparison.Ordinal);
        return text;
    }

    /// <summary>The version a player reads (the manifest's, as one plain bounded line; "" when it has none).</summary>
    public static string VersionText(CatalogMod m) => m.Version.Length == 0 ? "" : Line(m.Version, MaxVersion);

    /// <summary>The name a player reads: the mod's own name (one plain bounded line); one that is only its id or a file name
    /// ("flame-altars", "CarryOn.dll") in words ("Flame Altars", "CarryOn"). Never empty.</summary>
    public static string DisplayName(CatalogMod m)
    {
        var name = Line(m.Name, MaxName);
        if (name.Length == 0) name = Line(m.Id, MaxName);
        var file = name.Length > 4 && name.EndsWith(".dll", StringComparison.OrdinalIgnoreCase);
        if (file) name = name[..^4];
        // a real name (words, or anything but the id) stays as the mod wrote it
        if (!file && (name.Contains(' ') || !string.Equals(name, m.Id, StringComparison.OrdinalIgnoreCase)))
            return name.Length > 0 ? name : "?";
        return Words(name);
    }

    /// <summary>An id in words: "workshop-library" -> "Workshop Library", "dye_ledger" -> "Dye Ledger"; a name without a
    /// separator keeps its letters, the first one a capital ("CarryOn", "tweaks" -> "Tweaks").</summary>
    public static string Words(string id)
    {
        if (id.Length == 0) return "?";
        if (id.IndexOfAny(['-', '_', '.']) < 0) return char.ToUpperInvariant(id[0]) + id[1..];
        var sb = new StringBuilder(id.Length);
        foreach (var part in id.Split(['-', '_', '.'], StringSplitOptions.RemoveEmptyEntries))
        {
            if (sb.Length > 0) sb.Append(' ');
            sb.Append(char.ToUpperInvariant(part[0])).Append(part.AsSpan(1));
        }
        return sb.Length > 0 ? sb.ToString() : id;
    }

    /// <summary>A catalog engine kind in a row's words (singular: "Kiln", "ShroudForge", "Native DLL").</summary>
    public static string EngineLabel(string engine) => engine switch
    {
        "native" => KilnText.T("modspage.engine.native"),
        "plugin" => KilnText.T("modspage.engine.plugin"),
        "chain" => KilnText.T("modspage.engine.chain"),
        _ => ModCatalog.EngineName(engine),
    };

    /// <summary>A row's second line: "Iona Vale · Kiln", or the engine alone while no author is known.</summary>
    public static string Subtitle(CatalogMod m, ModAbout? about) =>
        about is { Authors.Length: > 0 } a ? a.Authors + " · " + EngineLabel(m.Engine) : EngineLabel(m.Engine);

    /// <summary>A row's badge: the state's words and tone; a package kiln-sfi warns about shows that warning instead (the
    /// do-not-save warning stays attached to its package).</summary>
    public static (string Text, UiTone Tone) Badge(ModPackageState s, SfiWarning? doNotSave)
    {
        if (doNotSave is { } w)
            return w.MustNotSave ? (KilnText.T("modspage.state.do_not_save"), UiTone.Bad) : (KilnText.T("modspage.state.off_this_start"), UiTone.Warn);
        return s switch
        {
            ModPackageState.On => (KilnText.T("modspage.state.on"), UiTone.Ok),
            ModPackageState.Error => (KilnText.T("modspage.state.error"), UiTone.Bad),
            ModPackageState.NeedsRestart => (KilnText.T("modspage.state.restart"), UiTone.Warn),
            ModPackageState.NotLoaded => (KilnText.T("modspage.state.not_loaded"), UiTone.Neutral),
            _ => (KilnText.T("modspage.state.off"), UiTone.Neutral),
        };
    }

    /// <summary>The range counter: the rows in view (partly visible ones included; 0-based <paramref name="first"/> to
    /// <paramref name="last"/>) of <paramref name="count"/> filtered rows, "12–19 of 46"; "0 of 46" with none in view.</summary>
    public static string RangeText(int first, int last, int count)
    {
        if (count <= 0 || first < 0 || last < first) return KilnText.T("modspage.list.range_none", ("count", Math.Max(count, 0)));
        return KilnText.T("modspage.list.range", ("first", first + 1), ("last", Math.Min(last, count - 1) + 1), ("count", count));
    }

    /// <summary>Reads a page target: "engine:&lt;kind&gt;", "mod:&lt;id&gt;" or both joined by ';' (ShroudForge's F9:
    /// "engine:shroudforge;mod:sf-id"). False for anything else.</summary>
    public static bool TryParseTarget(string target, out string? engine, out string? mod)
    {
        engine = mod = null;
        if (string.IsNullOrWhiteSpace(target)) return false;
        foreach (var part in target.Split(';', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries))
        {
            var colon = part.IndexOf(':');
            if (colon <= 0 || colon == part.Length - 1) return false;
            var (k, v) = (part[..colon], part[(colon + 1)..]);
            if (k == "engine" && engine is null) engine = v;
            else if (k == "mod" && mod is null) mod = v;
            else return false;
        }
        return engine is not null || mod is not null;
    }

    /// <summary>The Kiln mods with a launch-time setting ([RequiresRestart]) saved but not running yet, by mod id.</summary>
    public static HashSet<string> RestartPending(IEnumerable<(string ModId, IReadOnlyList<ConfigEntry> Entries)> configs)
    {
        var ids = new HashSet<string>(StringComparer.Ordinal);
        foreach (var (id, entries) in configs)
            if (!ids.Contains(id) && entries.Any(e => e.RequiresRestart && e.PendingRestart)) ids.Add(id);
        return ids;
    }
}

/// <summary>The library: the rows the filters leave, the selected mod, and what the scroll list should do next. One per
/// page (render thread).</summary>
internal sealed class ModsLibrary
{
    private List<ModsRow> _rows = [];
    private long _snapVersion = long.MinValue, _factsStamp = long.MinValue;
    private int _generation = int.MinValue;
    private bool _filtersChanged = true, _wantChanged;
    private (string? Engine, string Mod)? _pending;

    /// <summary>The search term.</summary>
    public string Search { get; private set; } = "";
    /// <summary>The engine selector's choice.</summary>
    public ModsEngine Engine { get; private set; }
    /// <summary>The state tab.</summary>
    public ModsStateTab Tab { get; private set; }

    /// <summary>The filtered rows, in the catalog's order.</summary>
    public IReadOnlyList<ModsRow> Rows => _rows;

    /// <summary>Every installed mod (the counter "46 mods": the catalog, not the filters).</summary>
    public int Total { get; private set; }

    /// <summary>The names of every Kiln mod in the catalog (whose menu entries their details offer; Ui.Menus names an entry's
    /// owner by its name).</summary>
    public IReadOnlySet<string> KilnNames { get; private set; } = new HashSet<string>(StringComparer.Ordinal);

    /// <summary>The selected mod's key (<see cref="ModManagerLogic.KeyOf"/>), or null with no rows.</summary>
    public string? SelectedKey { get; private set; }

    /// <summary>The selected row's index in <see cref="Rows"/>, -1 for none.</summary>
    public int SelectedIndex { get; private set; } = -1;

    /// <summary>The selected row, or null.</summary>
    public ModsRow? Selected => SelectedIndex >= 0 && SelectedIndex < _rows.Count ? _rows[SelectedIndex] : null;

    /// <summary>The filters are not the defaults (the empty list's "Clear filters").</summary>
    public bool Filtered => Search.Trim().Length > 0 || Engine != ModsEngine.All || Tab != ModsStateTab.All;

    private bool _top, _reveal;

    /// <summary>True once after a search or filter change: the scroll list starts at its first row (UiScrollList.ScrollToTop).</summary>
    public bool TakeTop()
    {
        var t = _top;
        _top = false;
        return t;
    }

    /// <summary>True once when the selection was set by something other than the list (a refresh moved it, an open asked for
    /// a mod): the scroll list scrolls it fully into view (UiScrollList.Reveal).</summary>
    public bool TakeReveal()
    {
        var r = _reveal;
        _reveal = false;
        return r;
    }

    /// <summary>Sets the filters; true when one changed (the list then starts at the first match).</summary>
    public bool SetFilters(string search, ModsEngine engine, ModsStateTab tab)
    {
        search ??= "";
        if (search == Search && engine == Engine && tab == Tab) return false;
        Search = search;
        Engine = engine;
        Tab = tab;
        _filtersChanged = true;
        _pending = null;  // the player chose: an open's wish is over
        return true;
    }

    /// <summary>Back to every mod (the empty list's "Clear filters").</summary>
    public bool ClearFilters() => SetFilters("", ModsEngine.All, ModsStateTab.All);

    /// <summary>A programmatic open: the engine's mods (or all), no search, every state, and the mod <paramref name="mod"/>
    /// of engine kind <paramref name="engine"/> selected once a list has it.</summary>
    public void Want(string? engine, string? mod)
    {
        var group = engine is null ? ModsEngine.All : ModsRules.GroupOf(engine);
        SetFilters("", group, ModsStateTab.All);
        _pending = mod is null ? null : (engine, mod);
        _wantChanged = mod is not null;  // the same filters: the list still looks for the mod at its next update
    }

    /// <summary>The row the player chose (a click, the arrows, free scrolling: UiScrollList.Selected).</summary>
    public void SelectIndex(int index)
    {
        if (index < 0 || index >= _rows.Count)
        {
            if (_rows.Count == 0) (SelectedIndex, SelectedKey) = (-1, null);
            return;
        }
        SelectedIndex = index;
        SelectedKey = _rows[index].Key;
    }

    /// <summary>Rebuilds the rows when the snapshot, the facts, the language or the filters changed (not every frame).
    /// True when it rebuilt.</summary>
    public bool Update(CatalogSnapshot snap, IModsFacts facts)
    {
        var generation = KilnText.Generation;
        var stamp = facts.Stamp;
        if (!_filtersChanged && !_wantChanged && snap.Version == _snapVersion && stamp == _factsStamp && generation == _generation)
            return false;
        var filtersChanged = _filtersChanged;
        _filtersChanged = _wantChanged = false;
        _snapVersion = snap.Version;
        _factsStamp = stamp;
        _generation = generation;
        Total = snap.Mods.Count;
        var kiln = new HashSet<string>(StringComparer.Ordinal);
        foreach (var m in snap.Mods)
            if (m.Engine == "kiln") kiln.Add(m.Name);
        KilnNames = kiln;

        var rows = new List<ModsRow>();
        foreach (var m in snap.Mods)
        {
            if (Engine != ModsEngine.All && ModsRules.GroupOf(m.Engine) != Engine) continue;
            var state = ModsRules.StateOf(m, facts.NeedsRestart(m));
            if (!ModsRules.InTab(state, Tab)) continue;
            var about = facts.About(m);
            if (!ModsRules.Matches(m, about, Search)) continue;
            var dns = facts.DoNotSave(m);
            var (badge, tone) = ModsRules.Badge(state, dns);
            rows.Add(new ModsRow(m, ModManagerLogic.KeyOf(m), state, ModsRules.DisplayName(m), ModsRules.Subtitle(m, about), badge, tone, dns,
                ModsRules.VersionText(m)));
        }
        _rows = rows;

        // an open's mod, once a real list has its engine's rows (before the first list nothing is known to be gone)
        if (_pending is { } want && !ReferenceEquals(snap, CatalogSnapshot.Empty) && snap.Mods.Count > 0)
        {
            _pending = null;
            var i = rows.FindIndex(r => r.Mod.Id == want.Mod && (want.Engine is null || r.Mod.Engine == want.Engine));
            if (i >= 0)
            {
                SelectIndex(i);
                _reveal = true;
                return true;
            }
        }
        if (filtersChanged)
        {
            // a search or filter change starts at the first match
            if (rows.Count > 0) SelectIndex(0);
            else (SelectedIndex, SelectedKey) = (-1, null);
            _top = true;
            return true;
        }
        // a refresh: the same mod stays selected (and in view where it moved to); a mod that went gives way to the first row
        var keep = SelectedKey is null ? -1 : rows.FindIndex(r => r.Key == SelectedKey);
        if (keep >= 0)
        {
            if (keep != SelectedIndex) _reveal = true;
            SelectIndex(keep);
        }
        else if (rows.Count > 0)
        {
            SelectIndex(0);
            _reveal = SelectedKey is not null;
        }
        else (SelectedIndex, SelectedKey) = (-1, null);
        return true;
    }
}

/// <summary>What the detail's main (gold) action does.</summary>
internal enum ModPrimaryAction
{
    /// <summary>Shows or hides the mod's ids and paths (the installation on demand).</summary>
    Installation = 0,
    /// <summary>Does what the mod's entry in the game's menu does (Flame Altars: "Open altar ledger").</summary>
    MenuEntry = 1,
    /// <summary>ShroudForge's switch, or an EMF mod's (EmfSwitch.cs), on.</summary>
    Enable = 2,
    /// <summary>ShroudForge's switch, or an EMF mod's, off.</summary>
    Disable = 3,
}

/// <summary>The facts of the selected mod's detail beyond its row.</summary>
/// <param name="Process">client or server: where Kiln runs (the side words).</param>
/// <param name="Snapshot">The catalog (dependencies and their names).</param>
/// <param name="Entries">The mod's entries in the game's menu the player can open where they are.</param>
/// <param name="HasSettings">The mod has a settings form (the Settings action, S, X / Square).</param>
/// <param name="SwitchOn">ShroudForge's switch as saved, or an EMF mod's (EmfSwitchUi.SwitchOn); null when the mod has no
/// switch here (not read yet, a Library copy, unreadable, or another engine).</param>
/// <param name="RawShown">The ids and paths are shown (the installation action's state).</param>
/// <param name="ChangelogMuted">The player asked not to see this mod's updates in the main menu again (the seen file's mute).</param>
internal readonly record struct ModDetailFacts(string Process, CatalogSnapshot Snapshot, IReadOnlyList<GameMenuRow> Entries,
    bool HasSettings, bool? SwitchOn, bool RawShown, bool ChangelogMuted = false);

/// <summary>What the detail pane says about a mod (pure: tests check it per kind of mod).</summary>
internal sealed record ModDetail
{
    /// <summary>The eyeline's caption: "Kiln mod", "ShroudForge mod" (drawn in capitals).</summary>
    public required string Caption { get; init; }
    public required string Title { get; init; }
    /// <summary>"By Iona Vale · Version 1.4.2" (either part alone when the other is not known; empty with neither).</summary>
    public required string Byline { get; init; }
    public required string Description { get; init; }
    public required string Badge { get; init; }
    public required UiTone Tone { get; init; }
    /// <summary>The player-facing issue (before the diagnostics), its recovery, and their tone; null for none.</summary>
    public string? Problem { get; init; }
    public string? Help { get; init; }
    public UiTone ProblemTone { get; init; }
    /// <summary>The installation pairs: Runs on, Load order / Missing requirement.</summary>
    public IReadOnlyList<(string Key, string Value)> Pairs { get; init; } = [];
    public ModPrimaryAction Primary { get; init; }
    public required string PrimaryLabel { get; init; }
    /// <summary>The main action shows but cannot be used (an EMF mod switched off in the launcher's profile).</summary>
    public bool PrimaryDisabled { get; init; }
    /// <summary>An EMF mod's lines about its switch (when it applies, the profile, the mods that stop with it).</summary>
    public IReadOnlyList<(string Text, UiTone Tone)> SwitchNotes { get; init; } = [];
    /// <summary>The menu entry the main action runs (<see cref="ModPrimaryAction.MenuEntry"/>).</summary>
    public GameMenuRow? PrimaryEntry { get; init; }
    /// <summary>The mod's other entries in the game's menu (each with an Open button).</summary>
    public IReadOnlyList<GameMenuRow> MoreEntries { get; init; } = [];
    /// <summary>The installation's own toggle shows (a quiet line under the pairs) because the main action is something else.</summary>
    public bool InstallationAction { get; init; }
    public string InstallationLabel { get; init; } = "";
    public bool Settings { get; init; }
    /// <summary>The ids and paths shown on demand (key, value), the dependencies after them.</summary>
    public IReadOnlyList<(string Key, string Value)> Raw { get; init; } = [];
    public IReadOnlyList<(string Text, UiTone Tone)> Needs { get; init; } = [];
    /// <summary>What the engine is and what it says about itself this start (shown with the ids and paths).</summary>
    public string EngineNotes { get; init; } = "";
    public SfiWarning? DoNotSave { get; init; }
    /// <summary>A Kiln mod's notes per version, newest first (the WHAT'S NEW section); empty for the rest.</summary>
    public IReadOnlyList<ModChangelogEntry> Changelog { get; init; } = [];
    /// <summary>The player muted this mod's "What's new" window (the section's switch "Show after updates" is off).</summary>
    public bool ChangelogMuted { get; init; }

    /// <summary>The detail of <paramref name="row"/>'s mod.</summary>
    public static ModDetail For(ModsRow row, ModAbout? about, in ModDetailFacts f)
    {
        var m = row.Mod;
        var author = about?.Authors ?? "";
        var version = row.Version;
        var byline = author.Length > 0 && version.Length > 0 ? KilnText.T("modspage.detail.by_version", ("author", author), ("version", version))
            : author.Length > 0 ? KilnText.T("modspage.detail.by", ("author", author))
            : version.Length > 0 ? KilnText.T("modspage.detail.version", ("version", version)) : "";
        var description = about is { Description.Length: > 0 } a ? a.Description : ModCatalog.EngineAbout(m.Engine);

        // the problem first: what went wrong and what to do about it
        string? problem = null, help = m.Help;
        var problemTone = UiTone.Info;
        if (row.State == ModPackageState.Error)
        {
            problem = m.Reason ?? KilnText.T("modspage.detail.failed");
            problemTone = UiTone.Bad;
        }
        else if (m.Warn && m.Reason is not null)
        {
            problem = m.Reason;
            problemTone = UiTone.Warn;
        }
        else if (m.Reason is not null) problem = m.Reason;  // (a restart the badge says: no box, plate 01)
        if (problem is null && help is not null) problem = "";

        // dependencies (Kiln mods): the first required one that is not loaded names the error
        var needs = new List<(string, UiTone)>();
        string? missing = null;
        if (m.Engine == "kiln")
            foreach (var d in m.Dependencies)
            {
                var dep = d.Id == "kiln" ? null : f.Snapshot.Mods.FirstOrDefault(x => x.Engine == "kiln" && x.Id == d.Id);
                var have = d.Id == "kiln" || dep is { State: ModRunState.Loaded };
                var name = d.Id == "kiln" ? "Kiln" : dep is not null ? ModsRules.DisplayName(dep) : ModsRules.Words(d.Id);
                var range = d.VersionRange is "*" or "" ? "" : d.VersionRange;
                var key = have ? d.Optional ? "mods.details.dependency_optional" : "mods.details.dependency"
                    : d.Optional ? "mods.details.dependency_optional_off" : "mods.details.dependency_missing";
                // without a range the words close up ("Workshop Library: missing", not "Workshop Library : missing")
                var text = KilnText.T(key, ("id", name), ("range", range));
                if (range.Length == 0) text = text.Replace("  ", " ").Replace(" :", ":");
                needs.Add((text.Trim(), have ? UiTone.Neutral : d.Optional ? UiTone.Info : UiTone.Bad));
                if (!have && !d.Optional) missing ??= name;
            }

        var pairs = new List<(string, string)>();
        if (m.Side.Length > 0) pairs.Add((KilnText.T("modspage.detail.runs_on"), ModManagerLogic.SideText(m.Side, f.Process, m.Engine)));
        if (row.State == ModPackageState.Error && missing is not null)
            pairs.Add((KilnText.T("modspage.detail.missing_requirement"), missing));
        else if (m.Engine == "kiln")
            pairs.Add((KilnText.T("modspage.detail.load_order"), m.LoadIndex >= 0
                ? KilnText.T("modspage.detail.position", ("number", m.LoadIndex + 1)) : KilnText.T("modspage.detail.not_loaded")));

        // the main action: the mod's own entry in the game's menu, else ShroudForge's or an EMF mod's switch, else the
        // installation
        var installLabel = f.RawShown ? KilnText.T("modspage.detail.hide_installation")
            : row.State == ModPackageState.Error ? KilnText.T("modspage.detail.view_error") : KilnText.T("modspage.detail.view_installation");
        var primary = ModPrimaryAction.Installation;
        var primaryLabel = installLabel;
        GameMenuRow? entry = null;
        IReadOnlyList<GameMenuRow> more = [];
        if (f.Entries.Count > 0)
        {
            primary = ModPrimaryAction.MenuEntry;
            entry = f.Entries[0];
            primaryLabel = entry.Text;
            more = f.Entries.Skip(1).ToArray();
        }
        else if (m.Engine == "shroudforge" && f.SwitchOn is { } on)
        {
            primary = on ? ModPrimaryAction.Disable : ModPrimaryAction.Enable;
            primaryLabel = on ? KilnText.T("modspage.detail.disable") : KilnText.T("modspage.detail.enable");
        }
        // an EMF mod's: kiln-emf's ini, at the next start; one the launcher's profile has off shows it, disabled
        var switchNotes = new List<(string, UiTone)>();
        var disabled = false;
        if (EmfSwitch.KindOf(m) == EmfSwitchKind.OffInProfile)
        {
            (primary, primaryLabel, disabled) = (ModPrimaryAction.Enable, KilnText.T("modspage.detail.enable"), true);
            switchNotes.Add((KilnText.T("emf.switch.profile_off"), UiTone.Warn));
        }
        else if (EmfSwitch.KindOf(m) == EmfSwitchKind.Switch && f.SwitchOn is { } emfOn)
        {
            primary = emfOn ? ModPrimaryAction.Disable : ModPrimaryAction.Enable;
            primaryLabel = emfOn ? KilnText.T("modspage.detail.disable") : KilnText.T("modspage.detail.enable");
            switchNotes.Add((KilnText.T("emf.switch.next"), UiTone.Neutral));
            if (EmfSwitch.Dependants(m, f.Snapshot) is { Count: > 0 } stop)
                switchNotes.Add((KilnText.T("emf.switch.dependants", ("mods", string.Join(", ", stop))), UiTone.Warn));
        }

        var raw = new List<(string, string)> { (KilnText.T("modspage.detail.raw_id"), m.Id) };
        var engineWord = m.Word.Length > 0 && !string.Equals(m.Word, m.Engine, StringComparison.OrdinalIgnoreCase)
            ? ModCatalog.EngineName(m.Engine) + " · " + m.Word : ModCatalog.EngineName(m.Engine);
        raw.Add((KilnText.T("modspage.detail.raw_engine"), engineWord));
        if (m.Folder is { Length: > 0 } folder) raw.Add((KilnText.T("modspage.detail.raw_folder"), folder));
        var note = f.Snapshot.Engines.FirstOrDefault(e => e.Kind == m.Engine)?.Note;
        var notes = string.Join(" ", new[] { ModCatalog.EngineAbout(m.Engine), note ?? "" }.Where(t => t.Length > 0));

        return new ModDetail
        {
            Caption = KilnText.T("modspage.detail.kind", ("engine", ModsRules.EngineLabel(m.Engine))),
            Title = row.Title,
            Byline = byline,
            Description = description,
            Badge = row.Badge,
            Tone = row.Tone,
            Problem = problem,
            Help = help,
            ProblemTone = problemTone,
            Pairs = pairs,
            Primary = primary,
            PrimaryLabel = primaryLabel,
            PrimaryDisabled = disabled,
            SwitchNotes = switchNotes,
            PrimaryEntry = entry,
            MoreEntries = more,
            InstallationAction = primary != ModPrimaryAction.Installation,
            InstallationLabel = installLabel,
            Settings = f.HasSettings,
            Raw = raw,
            Needs = needs,
            EngineNotes = notes,
            DoNotSave = row.DoNotSave,
            Changelog = m.Engine == "kiln" ? m.Changelog : [],
            ChangelogMuted = f.ChangelogMuted,
        };
    }
}

/// <summary>The authors and descriptions of the mods, read from their manifests on a worker (kiln.mod.json for Kiln mods,
/// mod.json for ShroudForge, EML, XHL, EMF and Shroudtopia mods). The render thread asks <see cref="Get"/> (never a file
/// read) and <see cref="Want"/> (starts one read of the mods not known yet).</summary>
internal sealed class ModAboutCache
{
    /// <summary>The largest manifest read, in bytes.</summary>
    internal const int MaxBytes = 1 << 20;
    /// <summary>The most of an authors line and a description kept.</summary>
    internal const int MaxAuthors = 160, MaxDescription = 1200;

    private readonly ConcurrentDictionary<(string Engine, string Folder), ModAbout> _known = new();
    private readonly Func<string, string, ModAbout> _read;
    private Task? _running;
    private long _stamp;

    public ModAboutCache(Func<string, string, ModAbout>? read = null) => _read = read ?? Read;

    /// <summary>Bumped when a read finished (the library rebuilds its rows: authors are searchable).</summary>
    public long Stamp => Interlocked.Read(ref _stamp);

    /// <summary>The engines whose mods have a manifest Kiln reads here.</summary>
    public static bool HasManifest(string engine) => engine is "kiln" or "shroudforge" or "eml" or "xhl" or "emf" or "shroudtopia";

    /// <summary>What is known of a mod: its manifest's words, <see cref="ModAbout.None"/> for a mod without a manifest
    /// here, null while it is not read yet.</summary>
    public ModAbout? Get(CatalogMod m)
    {
        if (m.Folder is not { Length: > 0 } folder || !HasManifest(m.Engine)) return ModAbout.None;
        if (m.Engine == "kiln") folder = ModFiles.ContentDirectory(folder);
        return _known.TryGetValue((m.Engine, folder), out var a) ? a : null;
    }

    /// <summary>Starts a read of the mods of <paramref name="mods"/> not known yet (one read at a time; render thread).</summary>
    public void Want(IReadOnlyList<CatalogMod> mods)
    {
        if (_running is { IsCompleted: false }) return;
        List<(string, string)>? missing = null;
        foreach (var m in mods)
            if (m.Folder is { Length: > 0 } f && HasManifest(m.Engine))
            {
                if (m.Engine == "kiln") f = ModFiles.ContentDirectory(f);
                if (!_known.ContainsKey((m.Engine, f))) (missing ??= []).Add((m.Engine, f));
            }
        if (missing is null) return;
        _running = Task.Run(() =>
        {
            foreach (var key in missing.Distinct())
            {
                ModAbout about;
                try { about = _read(key.Item1, key.Item2); }
                catch (Exception e)
                {
                    about = ModAbout.None;  // nothing to show for it this session; the page goes on
                    if (Interlocked.Exchange(ref _failSaid, 1) == 0)
                        UiEngine.Log(LogLevel.Warn, $"Mods page: a mod's authors and description could not be read ({e.GetType().Name}: {e.Message}; said once)");
                }
                _known[key] = about;
            }
            Interlocked.Increment(ref _stamp);
        });
    }

    private int _failSaid;

    /// <summary>Waits for a running read (tests, the preview).</summary>
    internal void WaitForReads() => _running?.Wait();

    /// <summary>Reads one mod's manifest (a worker): <see cref="ModAbout.None"/> when there is none or it cannot be read.</summary>
    public static ModAbout Read(string engine, string folder)
    {
        if (engine == "kiln") folder = ModFiles.ContentDirectory(folder);
        var file = engine == "kiln" ? "kiln.mod.json" : "mod.json";
        try
        {
            var path = Path.Combine(folder, file);
            if (!File.Exists(path)) return ModAbout.None;
            // shared with a launcher writing it; never more than MaxBytes read, however large the file is or grows meanwhile
            using var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete);
            if (fs.Length > MaxBytes) return ModAbout.None;
            var buffer = new byte[(int)fs.Length + 1];  // one more: a file that grew since is being written (nothing shown)
            int read = 0, n;
            while (read < buffer.Length && (n = fs.Read(buffer, read, buffer.Length - read)) > 0) read += n;
            return read == buffer.Length ? ModAbout.None : Parse(buffer.AsSpan(0, read));
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            return ModAbout.None;
        }
    }

    /// <summary>A manifest's authors ("authors": a string or a list; else "author") and description, as one plain line each
    /// (control characters out, runs of spaces as one; a description keeps its line breaks). None for anything else.</summary>
    public static ModAbout Parse(ReadOnlySpan<byte> json)
    {
        if (json.StartsWith((ReadOnlySpan<byte>)[0xEF, 0xBB, 0xBF])) json = json[3..];
        try
        {
            var reader = new Utf8JsonReader(json, new JsonReaderOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
            using var doc = JsonDocument.ParseValue(ref reader);
            var root = doc.RootElement;
            if (root.ValueKind != JsonValueKind.Object) return ModAbout.None;
            var authors = new List<string>();
            if (root.TryGetProperty("authors", out var list))
            {
                if (list.ValueKind == JsonValueKind.String) authors.Add(list.GetString() ?? "");
                else if (list.ValueKind == JsonValueKind.Array)
                    foreach (var x in list.EnumerateArray())
                        if (x.ValueKind == JsonValueKind.String) authors.Add(x.GetString() ?? "");
            }
            if (authors.Count == 0 && root.TryGetProperty("author", out var one) && one.ValueKind == JsonValueKind.String)
                authors.Add(one.GetString() ?? "");
            var line = Clean(string.Join(", ", authors.Select(a => Clean(a, false, MaxAuthors)).Where(a => a.Length > 0)), false, MaxAuthors);
            var description = root.TryGetProperty("description", out var d) && d.ValueKind == JsonValueKind.String
                ? Clean(d.GetString() ?? "", true, MaxDescription) : "";
            return line.Length == 0 && description.Length == 0 ? ModAbout.None : new ModAbout(line, description);
        }
        catch (Exception e) when (e is JsonException or InvalidOperationException or ArgumentException)
        {
            return ModAbout.None;  // a lone surrogate escape, a broken file: nothing to show
        }
    }

    // Control and format characters out (a direction override would turn the rest of the line, a zero-width one hide
    // text), runs of white space as one space (line breaks kept for a description), at most `max` chars.
    internal static string Clean(string s, bool keepLines, int max)
    {
        var sb = new StringBuilder(Math.Min(s.Length, max + 1));
        var space = false;
        foreach (var c in s)
        {
            if (c == '\n' && keepLines)
            {
                while (sb.Length > 0 && sb[^1] == ' ') sb.Length--;
                if (sb.Length > 0 && !(sb.Length >= 2 && sb[^1] == '\n' && sb[^2] == '\n')) sb.Append('\n');
                space = false;
                continue;
            }
            if (char.IsWhiteSpace(c))
            {
                space = sb.Length > 0 && sb[^1] != '\n';
                continue;
            }
            if (char.IsControl(c) || char.GetUnicodeCategory(c) == System.Globalization.UnicodeCategory.Format) continue;
            if (space) sb.Append(' ');
            space = false;
            sb.Append(c);
            if (sb.Length >= max) break;
        }
        var text = sb.ToString().TrimEnd('\n', ' ');
        if (text.Length >= max && char.IsHighSurrogate(text[^1])) text = text[..^1];
        return text;
    }
}
