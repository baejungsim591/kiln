// SPDX-License-Identifier: MIT
// The Mods page's EMF switch (EmfSwitch.cs, 12-06): the edit of `enabled` in kiln-emf's <configDir>/emf/<id>.ini as
// kiln-emf reads it (only that value changes; a missing key, section or file is added), what it refuses (links, UTF-16,
// large files, ids that are no file name), the writer the page queues to, and the texts in every locale.
using System.Runtime.CompilerServices;
using System.Text;
using System.Text.Json;
using Xunit;

namespace Kiln.EmfSwitchTests;

public sealed class EmfSwitchTests : IDisposable
{
    private readonly string _root = Path.Combine(Path.GetTempPath(), "kiln-emf-switch-" + Guid.NewGuid().ToString("N"));
    private string Config => Path.Combine(_root, "config");
    private string Ini(string id) => Path.Combine(Config, "emf", id + ".ini");

    public EmfSwitchTests() => Directory.CreateDirectory(Path.Combine(Config, "emf"));

    public void Dispose()
    {
        try { Directory.Delete(_root, true); }
        catch (IOException) { }
    }

    private static byte[] B(string s) => Encoding.UTF8.GetBytes(s);
    private static string S(byte[] b) => Encoding.UTF8.GetString(b);

    [Fact]
    public void Only_the_value_kiln_emf_reads_changes()
    {
        // a byte order mark, CRLF, comments, other sections; the first [kill_counter] (any case, spaces) is the one kiln-emf
        // reads, and its last `enabled` (any case) wins
        const string text = "\uFEFF; mine\r\n[other]\r\nenabled=1\r\n\r\n[ Kill_Counter ]\r\nEnabled = 1\r\nscale=2 ; x\r\n" +
                            "enabled =  yes  \r\n# end\r\n[kill_counter]\r\nenabled=1\r\n";
        Assert.True(EmfIni.Enabled(B(text), "kill_counter"));
        var off = EmfIni.SetEnabled(B(text), "kill_counter", false);
        Assert.Equal(text.Replace("enabled =  yes  ", "enabled =  0  "), S(off));
        Assert.False(EmfIni.Enabled(off, "kill_counter"));
        Assert.Equal(S(off), S(EmfIni.SetEnabled(off, "kill_counter", false)));  // already off: the same bytes
        Assert.Equal(text, S(EmfIni.SetEnabled(B(text), "kill_counter", true)));  // "yes" is on already

        // no `enabled` in its section: one line after the header, in the file's line ending
        Assert.Equal("[a]\nenabled=1\nx=1\n", S(EmfIni.SetEnabled(B("[a]\nx=1\n"), "a", true)));
        Assert.Equal("[a]\r\nenabled=0\r\nx=1\r\n", S(EmfIni.SetEnabled(B("[a]\r\nx=1\r\n"), "a", false)));
        Assert.Equal("[a]\nenabled=0\n", S(EmfIni.SetEnabled(B("[a]"), "a", false)));
        Assert.Equal("[a]\r\nenabled=1\r\n", S(EmfIni.SetEnabled(B("[a]\r\nenabled=\r\n"), "a", true)));
        // no section: added at the end; keys before the first section are no mod's
        Assert.Equal("enabled=0\n[b]\nx=1\n\n[a]\nenabled=1\n", S(EmfIni.SetEnabled(B("enabled=0\n[b]\nx=1"), "a", true)));
        Assert.Null(EmfIni.Enabled(B("enabled=0\n[b]\nx=1"), "a"));
        Assert.Null(EmfIni.Enabled(B("[a]\nenabled=maybe\n"), "a"));
    }

    [Fact]
    public void A_missing_file_is_made_with_its_section_and_a_second_write_of_the_same_value_writes_nothing()
    {
        Directory.Delete(Path.Combine(Config, "emf"));
        Assert.Null(EmfIni.Read(Config, "kill_counter"));
        Assert.True(EmfIni.Write(Config, "kill_counter", false));
        var text = File.ReadAllText(Ini("kill_counter"));
        Assert.EndsWith("\n[kill_counter]\nenabled=0\n", "\n" + text);
        Assert.False(EmfIni.Read(Config, "kill_counter"));
        var at = File.GetLastWriteTimeUtc(Ini("kill_counter"));
        File.SetLastWriteTimeUtc(Ini("kill_counter"), at.AddMinutes(-5));
        Assert.False(EmfIni.Write(Config, "kill_counter", false));
        Assert.Equal(at.AddMinutes(-5), File.GetLastWriteTimeUtc(Ini("kill_counter")));
        Assert.True(EmfIni.Write(Config, "kill_counter", true));
        Assert.True(EmfIni.Read(Config, "kill_counter"));
        Assert.Empty(Directory.GetFiles(Path.Combine(Config, "emf"), "*.tmp*"));
    }

    [Fact]
    public void Links_utf16_large_files_and_odd_ids_are_refused()
    {
        // a link to a file elsewhere: neither read nor written through
        var outside = Path.Combine(_root, "outside.ini");
        File.WriteAllText(outside, "[lua]\nenabled=1\n");
        File.CreateSymbolicLink(Ini("lua"), outside);
        Assert.Throws<EmfIniRefused>(() => EmfIni.Write(Config, "lua", false));
        Assert.Throws<EmfIniRefused>(() => EmfIni.Read(Config, "lua"));
        Assert.Equal("[lua]\nenabled=1\n", File.ReadAllText(outside));

        // a linked emf folder
        var other = Path.Combine(_root, "other");
        Directory.CreateDirectory(other);
        var config2 = Path.Combine(_root, "config2");
        Directory.CreateDirectory(config2);
        Directory.CreateSymbolicLink(Path.Combine(config2, "emf"), other);
        Assert.Throws<EmfIniRefused>(() => EmfIni.Write(config2, "lua", false));
        Assert.Empty(Directory.GetFiles(other));

        // UTF-16 (EMF's own files once a value is not ASCII): the menu leaves its encoding alone
        var wide = Encoding.Unicode.GetPreamble().Concat(Encoding.Unicode.GetBytes("[wide]\r\nenabled=1\r\n")).ToArray();
        File.WriteAllBytes(Ini("wide"), wide);
        Assert.Throws<EmfIniRefused>(() => EmfIni.Write(Config, "wide", false));
        Assert.Equal(wide, File.ReadAllBytes(Ini("wide")));

        File.WriteAllBytes(Ini("big"), new byte[EmfIni.MaxBytes + 1]);
        Assert.Throws<EmfIniRefused>(() => EmfIni.Write(Config, "big", false));

        foreach (var id in new[] { "", "../lua", "Lua", "a/b", new string('a', 49) })
        {
            Assert.False(EmfIni.ValidId(id));
            Assert.Throws<EmfIniRefused>(() => EmfIni.Write(Config, id, false));
        }
        Assert.True(EmfIni.ValidId("infested_elixir_wells"));
    }

    [Fact]
    public void The_page_queues_the_switch_to_its_writer_and_shows_what_it_did()
    {
        var m = new CatalogMod { Engine = "emf", Id = "kill_counter", Name = "Kill Counter", Emf = new EmfFacts(Config, true, false, ["lua"]) };
        Assert.Equal(Ini("kill_counter"), EmfSwitch.IniPath(m));
        EmfSwitchUi.Set(m, false);
        Assert.False(EmfSwitchUi.SwitchOn(m));  // at once, before the writer ran
        EmfSwitchUi.Flush();
        Assert.False(EmfIni.Read(Config, "kill_counter"));
        Assert.False(EmfSwitchUi.SwitchOn(m));
        Assert.Equal(("Saved: Kill Counter is configured off for the next game start.", true), EmfSwitchUi.Result(m));

        File.CreateSymbolicLink(Ini("lua"), Path.Combine(_root, "elsewhere.ini"));
        var lua = m with { Id = "lua", Name = "Lua" };
        EmfSwitchUi.Set(lua, false);
        EmfSwitchUi.Flush();
        var (text, ok) = EmfSwitchUi.Result(lua)!.Value;
        Assert.False(ok);
        Assert.StartsWith("Not saved: Kiln could not change ", text);
        Assert.True(EmfSwitchUi.SwitchOn(lua));  // what kiln-emf started with: the write did not happen
    }

    [Fact]
    public void The_writer_waits_for_the_shared_sidecar_then_reads_the_latest_settings()
    {
        File.WriteAllText(Ini("lua"), "[lua]\nenabled=1\nvalue=7\n");
        Task<bool> write;
        using (var held = new FileStream(Ini("lua") + ".lock", FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None))
        {
            write = Task.Run(() => EmfIni.Write(Config, "lua", false));
            Assert.False(write.Wait(150));
            // The other writer changes a setting before releasing its read/edit/rename lock.
            File.WriteAllText(Ini("lua"), "[lua]\nenabled=1\nvalue=8\n");
        }
        Assert.True(write.Wait(4000));
        Assert.True(write.Result);
        Assert.Equal("[lua]\nenabled=0\nvalue=8\n", File.ReadAllText(Ini("lua")));
        Assert.False(EmfIni.Write(Config, "lua", false));  // sidecar was released
    }

    [Fact]
    public void A_busy_sidecar_reports_not_saved_and_does_not_change_the_ini()
    {
        const string before = "[lua]\nenabled=1\nvalue=7\n";
        File.WriteAllText(Ini("lua"), before);
        var m = new CatalogMod { Engine = "emf", Id = "lua", Name = "Lua", Emf = new EmfFacts(Config, true, false, []) };
        using var held = new FileStream(Ini("lua") + ".lock", FileMode.OpenOrCreate, FileAccess.ReadWrite, FileShare.None);
        EmfSwitchUi.Set(m, false);
        EmfSwitchUi.Flush();
        var result = EmfSwitchUi.Result(m)!.Value;
        Assert.False(result.Ok);
        Assert.Contains("busy", result.Text, StringComparison.OrdinalIgnoreCase);
        Assert.Equal(before, File.ReadAllText(Ini("lua")));
        Assert.True(EmfSwitchUi.SwitchOn(m));
    }

    private static readonly string[] Keys =
    [
        "emf.switch.next", "emf.switch.profile_off", "emf.switch.dependants", "emf.switch.saved_on", "emf.switch.saved_off",
        "emf.switch.refused", "emf.switch.why_link", "emf.switch.why_wide", "emf.switch.why_large", "emf.switch.why_busy",
    ];

    /// <summary>The switch's texts are translated in every runtime locale (KilnTextKeysTests checks their placeholders).</summary>
    [Fact]
    public void Every_locale_has_the_switch_texts()
    {
        var dir = Path.Combine(RepoRoot(), "runtime", "locales");
        var files = Directory.GetFiles(dir, "*.json").Order(StringComparer.Ordinal).ToArray();
        Assert.Equal(11, files.Length);
        var en = Flat(Path.Combine(dir, "en.json"));
        foreach (var f in files)
        {
            var t = Flat(f);
            foreach (var k in Keys)
            {
                Assert.True(t.TryGetValue(k, out var v) && v.Trim().Length > 0, $"{Path.GetFileName(f)} has no {k}");
                if (Path.GetFileName(f) != "en.json") Assert.True(v != en[k], $"{Path.GetFileName(f)}: {k} is English");
            }
        }
    }

    private static Dictionary<string, string> Flat(string file)
    {
        var r = new Dictionary<string, string>(StringComparer.Ordinal);
        void Walk(JsonElement e, string path)
        {
            if (e.ValueKind == JsonValueKind.Object)
                foreach (var p in e.EnumerateObject()) Walk(p.Value, path.Length == 0 ? p.Name : path + "." + p.Name);
            else if (e.ValueKind == JsonValueKind.String) r[path] = e.GetString()!;
        }
        using var doc = JsonDocument.Parse(File.ReadAllBytes(file), new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
        Walk(doc.RootElement, "");
        return r;
    }

    private static string RepoRoot([CallerFilePath] string source = "")
    {
        var d = Path.GetDirectoryName(source);
        while (d is not null && !File.Exists(Path.Combine(d, "VERSION"))) d = Path.GetDirectoryName(d);
        return d ?? throw new InvalidOperationException("no repository above " + source);
    }
}
