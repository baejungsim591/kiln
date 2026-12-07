// SPDX-License-Identifier: MIT
// Settings > Kiln's "Graphics memory check for Kiln's menus" toggle: it reads and writes kiln.json "ui": {"overlayMemoryCheck"}
// (what kiln.ui's vk.cpp reads at start), nothing else; KILN_UI_MEMORY_CHECK as kiln.ui reads it.
using Kiln.FakeUi;
using Xunit;

namespace Kiln;

[Collection(UiSerial.Name)]
public sealed class OverlayMemoryCheckTests : IDisposable
{
    private readonly string _path = Path.Combine(Path.GetTempPath(), "kiln-memcheck-" + Guid.NewGuid().ToString("N") + ".json");

    public OverlayMemoryCheckTests()
    {
        OverlayMemoryCheck.ResetForTests();
        OverlayMemoryCheck.PathOverride = _path;
    }

    public void Dispose()
    {
        OverlayMemoryCheck.ResetForTests();
        File.Delete(_path);
    }

    [Theory]
    [InlineData("", true)]
    [InlineData("{}", true)]
    [InlineData("{\"ui\": {}}", true)]
    [InlineData("{\"ui\": {\"overlayMemoryCheck\": true}}", true)]
    [InlineData("{\"ui\": {\"overlayMemoryCheck\": false}}", false)]
    [InlineData("// mine\n{\"ui\": {/* 4 GB */ \"overlayMemoryCheck\": false,}}", false)]
    [InlineData("{\"ui\": {\"overlayMemoryCheck\": \"false\"}}", true)]
    [InlineData("{\"overlayMemoryCheck\": false}", true)]
    [InlineData("{\"ui\": {\"overlayMemoryCheck\": false}", true)]
    public void Reads_as_kiln_ui_does(string json, bool on) => Assert.Equal(on, OverlayMemoryCheck.Parse(json));

    [Theory]
    [InlineData("1", true)]
    [InlineData("0", false)]
    [InlineData(null, null)]
    [InlineData("", null)]
    [InlineData("true", null)]
    [InlineData("10", null)]
    public void The_variable_is_read_as_kiln_ui_does(string? env, bool? forced) => Assert.Equal(forced, OverlayMemoryCheck.Forced(env));

    [Fact]
    public void Splice_writes_only_the_key_and_keeps_the_file()
    {
        Assert.False(OverlayMemoryCheck.Parse(OverlayMemoryCheck.Splice("", false)));
        Assert.Equal("", OverlayMemoryCheck.Splice("", true));  // on is the default: no file written for it
        const string other = "{\n  // the player's\n  \"graphics\": { \"fpsCap\": 72 }\n}\n";
        var off = OverlayMemoryCheck.Splice(other, false);
        Assert.False(OverlayMemoryCheck.Parse(off));
        Assert.Contains("// the player's", off);
        Assert.Contains("\"fpsCap\": 72", off);
        Assert.Equal(other, OverlayMemoryCheck.Splice(other, true));
        const string look = "{\"ui\": {\"look\": \"kiln\"}}";
        var lookOff = OverlayMemoryCheck.Splice(look, false);
        Assert.False(OverlayMemoryCheck.Parse(lookOff));
        Assert.Contains("\"look\": \"kiln\"", lookOff);
        var backOn = OverlayMemoryCheck.Splice(lookOff, true);
        Assert.True(OverlayMemoryCheck.Parse(backOn));
        Assert.Contains("\"overlayMemoryCheck\": true", backOn);
        Assert.Equal(backOn, OverlayMemoryCheck.Splice(backOn, true));
        Assert.Throws<SfEditException>(() => OverlayMemoryCheck.Splice("[1]", false));
    }

    [Fact]
    public void The_toggle_reads_and_writes_kiln_json()
    {
        File.WriteAllText(_path, "{ \"ui\": { \"look\": \"game\" } }");
        var kiln = SettingsOwners.Source(SettingsOwners.KilnId)!;
        SettingField Field() => kiln.Owner().Fields.Single(f => f.Key == "overlay.memory_check");
        Assert.Equal(true, Field().Value);
        Assert.Equal(true, Field().Default);
        Assert.Equal(SettingControl.Toggle, Field().Kind);
        Assert.Equal("kiln.json · ui.overlayMemoryCheck", Field().RawId);

        Assert.True(kiln.Set("overlay.memory_check", false));
        Assert.Equal(false, Field().Value);  // shown at once
        var deadline = DateTime.UtcNow.AddSeconds(10);
        while (OverlayMemoryCheck.Parse(File.ReadAllText(_path)) && DateTime.UtcNow < deadline) Thread.Sleep(20);
        var text = File.ReadAllText(_path);
        Assert.False(OverlayMemoryCheck.Parse(text));
        Assert.Contains("\"look\": \"game\"", text);

        // a hand edit is read back
        File.WriteAllText(_path, "{ \"ui\": { \"overlayMemoryCheck\": true } }");
        File.SetLastWriteTimeUtc(_path, DateTime.UtcNow.AddSeconds(5));
        deadline = DateTime.UtcNow.AddSeconds(10);
        while (!(bool)Field().Value! && DateTime.UtcNow < deadline) Thread.Sleep(20);
        Assert.Equal(true, Field().Value);
        Assert.False(kiln.Set("overlay.memory_check", "off"));
    }
}
