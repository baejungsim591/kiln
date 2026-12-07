// SPDX-License-Identifier: MIT
// Where the Settings section's fields come from and go to (the in-game UI redesign, 0.2.0-dev.32.2, lane C3; DESIGN.md
// "Settings and actions", "Information architecture"):
//  - Settings > Kiln: the player's look of Kiln's UI from kiln.json's "ui" section (PlayerLook: look, background, opacity,
//    size, the game-look text scale, sounds, reduced motion, controller glyphs, language), the backdrop's "blur behind
//    menus" (Kiln's config "backdrop", lane backdrop, when it is registered), and Kiln's own generated configs (menus,
//    rules, knowledge, sync, ...), each change applied at once;
//  - Settings > Graphics: kiln.json's "graphics" section (GraphicsTools: frame cap, DLSS preset and render size, the
//    upscaler behind the game's FSR 3, the readout), when this kiln.ui has Kiln's graphics tools;
//  - Settings > <mod>: the mod's typed configs (ConfigFields over ConfigScreens' model), its own pages (Ui.AddConfigPage)
//    and its action rows (Ui.AddSettingsActions).
// One model for all (SettingsForm.cs). Render thread (the page's), apart from what the stores do themselves.
#pragma warning disable KILNX033 // the redesign's own use of its experimental surface

namespace Kiln;

/// <summary>An owner's fields and how a change is applied.</summary>
internal interface ISettingsSource
{
    /// <summary>The owner as it is now (its fields' values, markers).</summary>
    SettingsOwner Owner();

    /// <summary>Applies a field's value now. False when the key is not this source's or cannot be changed now.</summary>
    bool Set(string key, object value);

    /// <summary>A value typed for a slider field past its soft end (the inspector's exact value): the value when the text
    /// is one the field takes, else null.</summary>
    object? Typed(string key, string text) => null;

    /// <summary>Lines under the form (Graphics: what its tools do now); empty for none.</summary>
    IReadOnlyList<string> Notes() => [];
}

/// <summary>The owners the Settings directory lists and their sources.</summary>
internal static class SettingsOwners
{
    internal const string KilnId = "kiln", GraphicsId = "graphics";

    private static readonly KilnSource Kiln = new();
    private static readonly GraphicsSource Graphics = new();
    private static readonly Dictionary<string, ModSource> ModSources = new(StringComparer.Ordinal);

    /// <summary>Tests and the preview: list Graphics even without kiln.ui's graphics tools (null: when they are here).</summary>
    internal static bool? GraphicsListed;

    /// <summary>An owner's id for a mod: its mod id, unless that is one of Kiln's own owners' ("kiln", "graphics").</summary>
    internal static string IdOf(string modId) => modId is KilnId or GraphicsId ? "mod:" + modId : modId;

    /// <summary>The mods with something in Settings: a typed config, a page of their own, an action row.</summary>
    internal static IReadOnlyList<string> ModIds()
    {
        var ids = new HashSet<string>(StringComparer.Ordinal);
        try
        {
            foreach (var f in Config.All)
                if (f.ModId != KilnId) ids.Add(f.ModId);
        }
        catch (Exception) { }
        foreach (var m in UiEngine.ConfigPageMods()) ids.Add(m);
        foreach (var r in SettingsActions.All) ids.Add(r.ModId);
        return ids.ToArray();
    }

    /// <summary>Whether the mod <paramref name="modId"/> has anything in Settings: a typed config (its generated fields), a page of
    /// its own (Ui.AddConfigPage) or an action row (Ui.AddSettingsActions). The one definition the directory lists mods by and the
    /// Mods page's Settings button asks (<see cref="UiEngine.HasSettingsFor"/>); "kiln" (Kiln's own settings) always has. Any
    /// thread.</summary>
    internal static bool Has(string modId)
    {
        if (string.IsNullOrEmpty(modId)) return false;
        if (modId == KilnId) return true;
        try
        {
            foreach (var f in Config.All)
                if (f.ModId == modId) return true;
        }
        catch (Exception) { }
        return UiEngine.ConfigPageMods().Contains(modId) || SettingsActions.Of(modId).Count > 0;
    }

    /// <summary>The source of an owner id (a directory row, a route, a target "owner:&lt;id&gt;"); null when none has it.</summary>
    internal static ISettingsSource? Source(string id)
    {
        if (id == KilnId) return Kiln;
        if (id == GraphicsId) return GraphicsShown ? Graphics : null;
        var modId = id.StartsWith("mod:", StringComparison.Ordinal) ? id[4..] : id;
        if (modId.Length == 0 || modId == KilnId || !Has(modId)) return null;
        lock (ModSources)
        {
            if (!ModSources.TryGetValue(modId, out var s)) ModSources[modId] = s = new ModSource(modId);
            return s;
        }
    }

    private static bool GraphicsShown => GraphicsListed ?? GraphicsTools.Available;

    /// <summary>The owner ids the directory lists now: Kiln, Graphics (where Kiln's graphics tools are), then each mod's
    /// (<see cref="IdOf"/>). Cheap: no owner is read.</summary>
    internal static string[] Ids()
    {
        var ids = new List<string> { KilnId };
        if (GraphicsShown) ids.Add(GraphicsId);
        foreach (var m in ModIds())
            if (m != KilnId) ids.Add(IdOf(m));  // an action row added for "kiln" has no page of its own
        return [.. ids];
    }

    /// <summary>Every owner now: Kiln, Graphics (where Kiln's graphics tools are), then each mod.</summary>
    internal static List<SettingsOwner> All()
    {
        var list = new List<SettingsOwner>();
        foreach (var id in Ids())
            if (Source(id) is { } s) list.Add(s.Owner());
        return list;
    }

    /// <summary>The page's target: applies a change to an owner's field.</summary>
    internal sealed class Target : ISettingsTarget
    {
        /// <summary>Counts the changes applied through it (the page reads the form again after one).</summary>
        public long Revision { get; private set; }

        public void Set(string owner, string key, object value)
        {
            Revision++;
            Source(owner)?.Set(key, value);
        }
    }

    /// <summary>A mod's name as the menu shows it: its manifest's name, else its config's owner's, else its id in words (a row
    /// added for a mod Kiln does not know: never the raw id).</summary>
    internal static string ModName(string modId)
    {
        try
        {
            if (Mods.Get(modId)?.Name is { Length: > 0 } n) return n;
        }
        catch (Exception) { }
        try
        {
            if (Config.All.FirstOrDefault(f => f.ModId == modId)?.Owner?.Info.Name is { Length: > 0 } n) return n;
        }
        catch (Exception) { }
        return SettingsText.Humanize(modId);
    }

    /// <summary>A mod's place in the load order: Kiln's mod list, else the Mods page's catalog (a mod of another engine);
    /// <see cref="int.MaxValue"/> when neither knows it.</summary>
    internal static int LoadOrder(string modId)
    {
        try
        {
            if (Mods.Get(modId) is { LoadIndex: >= 0 } m) return m.LoadIndex;
        }
        catch (Exception) { }
        var row = ModCatalog.Snapshot(TimeSpan.FromSeconds(30)).Mods.FirstOrDefault(r => r.Id == modId);
        return row is { LoadIndex: >= 0 } ? row.LoadIndex : int.MaxValue;
    }

    internal static void ResetForTests()
    {
        lock (ModSources) ModSources.Clear();
        GraphicsListed = null;
    }

    // ---- a mod ----

    private sealed class ModSource(string modId) : ISettingsSource
    {
        public SettingsOwner Owner()
        {
            var files = ConfigFields.FilesOf(modId);
            return new SettingsOwner(IdOf(modId), ModName(modId), SettingsOwnerKind.Mod, ConfigFields.Of(files), modId,
                UiEngine.ConfigPageMods().Contains(modId), SettingsActions.Of(modId).Count > 0, LoadOrder(modId));
        }

        public bool Set(string key, object value) => ConfigFields.Apply(ConfigFields.FilesOf(modId), key, value);

        public object? Typed(string key, string text) => ConfigFields.Typed(ConfigFields.FilesOf(modId), key, text);
    }

    // ---- Settings > Kiln ----

    private sealed class KilnSource : ISettingsSource
    {
        // the backdrop lane's setting (Kiln's config "backdrop", kiln/config/backdrop-client.json): shown with the look
        internal const string BlurKey = "backdrop-client/blurBehindMenus";

        public SettingsOwner Owner()
        {
            var files = ConfigFields.FilesOf(KilnId);
            var fields = new List<SettingField>();
            var cur = PlayerLook.Current;
            var d = LookSettings.Default;
            var look = KilnText.T("settingspage.kiln.appearance");
            var (labels, ids) = LookPage.Choices(cur, UiThemes.Offered());
            fields.Add(new SettingField
            {
                Key = "look.look", Label = KilnText.T("settingspage.kiln.look"), Description = KilnText.T("settingspage.kiln.look_about"),
                Section = look, Kind = SettingControl.Choice, Value = LookPage.IdOf(cur), Default = d.Look,
                Choices = ids.Zip(labels, (i, l) => new SettingChoice(i, l)).ToArray(), RawId = "kiln.json · ui.look",
            });
            if (cur.Kind == UiLook.Translucent)
                fields.Add(Percent("look.background", "settingspage.kiln.background", "settingspage.kiln.background_about", look, cur.Background,
                    d.Background, 10, 100, "ui.background"));
            fields.Add(Percent("look.opacity", "settingspage.kiln.opacity", "settingspage.kiln.opacity_about", look, cur.Opacity, d.Opacity, 30, 100,
                "ui.opacity"));
            // the size and the text scale move the page under the pointer: applied when the slider is let go
            fields.Add(Percent("look.size", "settingspage.kiln.size", "settingspage.kiln.size_about", look, cur.Scale, d.Scale, 75, 150, "ui.scale") with
            {
                LiveDrag = false,
            });
            fields.Add(Percent("look.text_scale", "settingspage.kiln.text_scale", "settingspage.kiln.text_scale_about", look, cur.TextScale,
                d.TextScale, 80, 140, "ui.text_scale") with
            {
                Step = 20, LiveDrag = false,
            });
            var blur = files.FirstOrDefault(f => f.Id == "backdrop-client");
            ConfigEntry? be = null;
            try { be = blur?.Entries.FirstOrDefault(e => e.Path == "blurBehindMenus"); }
            catch (Exception) { }  // a config that cannot be read now: not shown this time (ConfigFields.Of skips it too)
            if (blur is not null && be is not null)
                fields.Add(ConfigFields.Field(blur, be, ConfigScreens.ReadOnly(blur), look) with
                {
                    Label = KilnText.T("settingspage.kiln.blur"), Description = KilnText.T("settingspage.kiln.blur_about"),
                    Choices = be.Options.Select(o => new SettingChoice(o, BlurWords(o))).ToArray(),
                });
            var feel = KilnText.T("settingspage.kiln.feedback");
            fields.Add(Toggle("look.sounds", "settingspage.kiln.sounds", "settingspage.kiln.sounds_about", feel, cur.Sounds, d.Sounds, "ui.sounds"));
            fields.Add(Toggle("look.reduced_motion", "settingspage.kiln.reduced_motion", "settingspage.kiln.reduced_motion_about", feel,
                cur.ReducedMotion, d.ReducedMotion, "ui.reduced_motion"));
            fields.Add(new SettingField
            {
                Key = "look.glyphs", Label = KilnText.T("settingspage.kiln.glyphs"), Description = KilnText.T("settingspage.kiln.glyphs_about"),
                Section = feel, Kind = SettingControl.Choice, Value = cur.Glyphs, Default = d.Glyphs, RawId = "kiln.json · ui.glyphs",
                Choices = LookSettings.GlyphFamilies.Select(g => new SettingChoice(g, KilnText.T("settingspage.kiln.glyph." + g))).ToArray(),
            });
            var (langLabels, langIds) = LanguagePage.Choices(cur.Language);
            fields.Add(new SettingField
            {
                Key = "look.language", Label = KilnText.T("settingspage.kiln.language"), Description = KilnText.T("settings.language.saved"),
                Section = KilnText.T("settingspage.kiln.language_caption"), Kind = SettingControl.Choice, Value = cur.Language,
                Default = KilnText.Auto, Choices = langIds.Zip(langLabels, (i, l) => new SettingChoice(i, l)).ToArray(),
                RawId = "kiln.json · ui.language",
            });
            // the overlay's graphics-memory check (kiln.json ui.overlayMemoryCheck, read by kiln.ui at start; the variable wins)
            var forced = OverlayMemoryCheck.Forced();
            var about = KilnText.T("settingspage.kiln.memory_check_about");
            if (forced is { } forcedOn) about += " " + (forcedOn ? KilnText.T("settingspage.kiln.memory_check_forced_on") : KilnText.T("settingspage.kiln.memory_check_forced_off"));
            fields.Add(Toggle("overlay.memory_check", "settingspage.kiln.memory_check", "settingspage.kiln.memory_check_about",
                KilnText.T("settingspage.kiln.overlay_caption"), OverlayMemoryCheck.Current(), true, "ui." + OverlayMemoryCheck.Key) with
            {
                Description = about,
            });
            // Kiln's own configs, each under its name
            foreach (var f in ConfigFields.Of(files, BlurKey, captionFiles: true)) fields.Add(f);
            return new SettingsOwner(KilnId, KilnText.T("settingspage.kiln.name"), SettingsOwnerKind.Kiln, fields, KilnId);
        }

        private static string BlurWords(string option) => option switch
        {
            "On" => KilnText.T("settingspage.kiln.blur_on"),
            "DimOnly" => KilnText.T("settingspage.kiln.blur_dim"),
            "Off" => KilnText.T("settingspage.kiln.blur_off"),
            _ => SettingsText.Humanize(option),
        };

        private static SettingField Percent(string key, string label, string about, string section, float value, float def, double min, double max,
            string raw) => new()
        {
            Key = key, Label = KilnText.T(label), Description = KilnText.T(about), Section = section, Kind = SettingControl.Slider,
            Value = (double)MathF.Round(value * 100), Default = (double)MathF.Round(def * 100), Min = min, Max = max, Step = 5, Unit = "%",
            RawId = "kiln.json · " + raw, LiveDrag = true,
        };

        private static SettingField Toggle(string key, string label, string about, string section, bool value, bool def, string raw) => new()
        {
            Key = key, Label = KilnText.T(label), Description = KilnText.T(about), Section = section, Kind = SettingControl.Toggle,
            Value = value, Default = def, RawId = "kiln.json · " + raw,
        };

        public bool Set(string key, object value)
        {
            if (key.Contains('/')) return ConfigFields.Apply(ConfigFields.FilesOf(KilnId), key, value);
            var cur = PlayerLook.Current;
            float Pct() => (float)(Convert.ToDouble(value, System.Globalization.CultureInfo.InvariantCulture) / 100);
            LookSettings? next = key switch
            {
                "look.look" when value is string id => LookPage.Pick(cur, id),
                "look.background" => cur with { Background = Pct() },
                "look.opacity" => cur with { Opacity = Pct() },
                "look.size" => cur with { Scale = Pct() },
                "look.text_scale" => cur with { TextScale = Pct() },
                "look.sounds" when value is bool b => cur with { Sounds = b },
                "look.reduced_motion" when value is bool b => cur with { ReducedMotion = b },
                "look.glyphs" when value is string g => cur with { Glyphs = g },
                "look.language" when value is string l => cur with { Language = l },
                _ => null,
            };
            if (key == "overlay.memory_check")
            {
                if (value is not bool on) return false;
                OverlayMemoryCheck.Change(on);
                return true;
            }
            if (next is null) return false;
            PlayerLook.Change(next);
            return true;
        }

        public object? Typed(string key, string text) =>
            key.Contains('/') ? ConfigFields.Typed(ConfigFields.FilesOf(KilnId), key, text) : null;
    }

    // ---- Settings > Graphics ----

    private sealed class GraphicsSource : ISettingsSource
    {
        public SettingsOwner Owner()
        {
            var cur = GraphicsTools.Current;
            var d = GraphicsSettings.Default;
            var status = GraphicsTools.Status();
            var fields = new List<SettingField>();
            var cap = KilnText.T("graphics.cap.caption");
            fields.Add(new SettingField
            {
                Key = "gfx.cap", Label = KilnText.T("graphics.cap.on"), Description = KilnText.T("graphics.cap.hint"), Section = cap,
                Kind = SettingControl.Toggle, Value = cur.FpsCap > 0, Default = d.FpsCap > 0, RawId = "kiln.json · graphics.fpsCap",
            });
            if (cur.FpsCap > 0)
                fields.Add(new SettingField
                {
                    Key = "gfx.fps", Label = KilnText.T("graphics.cap.fps"), Description = KilnText.T("graphics.cap.hint"), Section = cap,
                    Kind = SettingControl.Slider, Value = (double)cur.FpsCap, Default = 60.0, Min = GraphicsSettings.MinFps, Max = 360, Step = 1,
                    RawId = "kiln.json · graphics.fpsCap",
                });
            var dlss = KilnText.T("graphics.dlss.caption");
            fields.Add(new SettingField
            {
                Key = "gfx.preset", Label = KilnText.T("graphics.dlss.preset"), Description = KilnText.T("graphics.dlss.preset_hint"),
                Section = dlss, Kind = SettingControl.Choice, Value = cur.DlssPreset, Default = d.DlssPreset, RawId = "kiln.json · graphics.dlssPreset",
                Choices = GraphicsSettings.Presets.Select(p => new SettingChoice(p, p == "default" ? KilnText.T("settingspage.graphics.preset_default") : p)).ToArray(),
            });
            fields.Add(new SettingField
            {
                Key = "gfx.scale", Label = KilnText.T("graphics.dlss.scale"), Description = KilnText.T("graphics.dlss.scale_hint"),
                Section = dlss, Kind = SettingControl.Choice, Value = GraphicsSettings.ScaleName(cur.DlssScale), Default = GraphicsSettings.ScaleName(d.DlssScale),
                RawId = "kiln.json · graphics.dlssScale",
                Choices =
                [
                    new("game", KilnText.T("graphics.scale.game")), new("perMode", KilnText.T("graphics.scale.per_mode")),
                    new("custom", KilnText.T("graphics.scale.custom")),
                ],
            });
            if (cur.DlssScale == DlssScaleMode.Custom)
                fields.Add(Scale("gfx.render", KilnText.T("settingspage.graphics.render_scale"), dlss, cur.RenderScale, d.RenderScale));
            else if (cur.DlssScale == DlssScaleMode.PerMode)
            {
                fields.Add(Scale("gfx.mode.2", GraphicsPage.ModeName(2), dlss, cur.QualityScale, d.QualityScale));
                fields.Add(Scale("gfx.mode.1", GraphicsPage.ModeName(1), dlss, cur.BalancedScale, d.BalancedScale));
                fields.Add(Scale("gfx.mode.0", GraphicsPage.ModeName(0), dlss, cur.PerformanceScale, d.PerformanceScale));
                fields.Add(Scale("gfx.mode.3", GraphicsPage.ModeName(3), dlss, cur.UltraPerformanceScale, d.UltraPerformanceScale));
            }
            var up = KilnText.T("graphics.upscaler.caption");
            var now = status is { } st ? UpscalerStatus.FromNative(st) : null;
            var choice = UpscalerId(cur.Upscaler);
            fields.Add(new SettingField
            {
                Key = "gfx.upscaler", Label = KilnText.T("graphics.upscaler.choice"), Description = KilnText.T("graphics.upscaler.hint"),
                Section = up, Kind = SettingControl.Choice, Value = choice, Default = UpscalerId(d.Upscaler), RawId = "kiln.json · graphics.upscaler",
                RequiresRestart = true,
                // until the next start the game's own FSR 3 runs (GraphicsPage.RestartLine says when)
                Active = GraphicsPage.RestartLine(cur, now) is not null ? UpscalerId(UpscalerChoice.Game) : choice,
                Choices =
                [
                    new("game", KilnText.T("graphics.upscaler.game")), new("amd", KilnText.T("graphics.upscaler.amd")),
                    new("xess", KilnText.T("graphics.upscaler.xess")),
                ],
            });
            if (cur.Upscaler == UpscalerChoice.Amd)
                fields.Add(new SettingField
                {
                    Key = "gfx.amd", Label = KilnText.T("graphics.upscaler.amd_mode"), Description = KilnText.T("graphics.upscaler.amd_hint"),
                    Section = up, Kind = SettingControl.Choice, Value = ((int)cur.AmdUpscaler).ToString(System.Globalization.CultureInfo.InvariantCulture),
                    Default = ((int)d.AmdUpscaler).ToString(System.Globalization.CultureInfo.InvariantCulture), RawId = "kiln.json · graphics.amdUpscaler",
                    Choices =
                    [
                        new("0", KilnText.T("graphics.upscaler.amd_auto")), new("1", KilnText.T("graphics.upscaler.amd_fsr3")),
                        new("2", KilnText.T("graphics.upscaler.amd_fsr4")),
                    ],
                });
            fields.Add(new SettingField
            {
                Key = "gfx.readout", Label = KilnText.T("graphics.readout.on"), Description = KilnText.T("graphics.readout.hint"),
                Section = KilnText.T("graphics.readout.caption"), Kind = SettingControl.Toggle, Value = cur.Readout, Default = d.Readout,
                RawId = "kiln.json · graphics.readout",
            });
            return new SettingsOwner(GraphicsId, KilnText.T("settingspage.graphics.name"), SettingsOwnerKind.Graphics, fields);
        }

        private static string UpscalerId(UpscalerChoice c) => c switch { UpscalerChoice.Amd => "amd", UpscalerChoice.Xess => "xess", _ => "game" };

        private static SettingField Scale(string key, string label, string section, float value, float def) => new()
        {
            Key = key, Label = label, Description = KilnText.T("graphics.dlss.scale_hint"), Section = section, Kind = SettingControl.Slider,
            Value = (double)MathF.Round(value * 100), Default = (double)MathF.Round(def * 100), Min = 33, Max = 100, Step = 1, Unit = "%",
            LiveDrag = true, RawId = "kiln.json · graphics." + key[4..],
        };

        public bool Set(string key, object value)
        {
            var cur = GraphicsTools.Current;
            double Num() => Convert.ToDouble(value, System.Globalization.CultureInfo.InvariantCulture);
            float Pct() => (float)(Num() / 100);
            GraphicsSettings? next = key switch
            {
                "gfx.cap" when value is bool on => cur with { FpsCap = on ? (cur.FpsCap > 0 ? cur.FpsCap : 60) : 0 },
                "gfx.fps" => cur with { FpsCap = (int)Math.Round(Num()) },
                "gfx.preset" when value is string p => cur with { DlssPreset = p },
                "gfx.scale" when value is string m => cur with
                {
                    DlssScale = m switch { "perMode" => DlssScaleMode.PerMode, "custom" => DlssScaleMode.Custom, _ => DlssScaleMode.Game },
                },
                "gfx.render" => cur with { RenderScale = Pct() },
                "gfx.mode.2" => cur with { QualityScale = Pct() },
                "gfx.mode.1" => cur with { BalancedScale = Pct() },
                "gfx.mode.0" => cur with { PerformanceScale = Pct() },
                "gfx.mode.3" => cur with { UltraPerformanceScale = Pct() },
                "gfx.upscaler" when value is string u => cur with
                {
                    Upscaler = u switch { "amd" => UpscalerChoice.Amd, "xess" => UpscalerChoice.Xess, _ => UpscalerChoice.Game },
                },
                "gfx.amd" when value is string a && int.TryParse(a, out var n) => cur with { AmdUpscaler = (AmdUpscalerMode)n },
                "gfx.readout" when value is bool r => cur with { Readout = r },
                _ => null,
            };
            if (next is null) return false;
            GraphicsTools.Change(next);
            return true;
        }

        public IReadOnlyList<string> Notes()
        {
            var cur = GraphicsTools.Current;
            var st = GraphicsTools.Status();
            var lines = new List<string>(GraphicsPage.StatusLines(cur, st));
            if (GraphicsPage.FilesLine(cur) is { } files) lines.Add(files);
            return lines;
        }
    }
}
