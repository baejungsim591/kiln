// SPDX-License-Identifier: MIT
// The overlay's graphics-memory check (0.2.0-dev.32.29; native/services/ui/vk.cpp overlay_budget, docs/kiln/client.md):
// kiln.json "ui": {"overlayMemoryCheck": false} turns it off, KILN_UI_MEMORY_CHECK=0/1 wins over kiln.json. kiln.ui reads
// both once at start, so a change here applies on the next game start. Settings > Kiln shows it as a toggle; this is that
// toggle's reader and writer, on the one kiln.json (no second store), under PlayerLook.FileLock like the look and graphics.
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace Kiln;

internal static class OverlayMemoryCheck
{
    internal const string Key = "overlayMemoryCheck", EnvName = "KILN_UI_MEMORY_CHECK";

    private static readonly object Gate = new();
    private static bool _on = true;
    private static DateTime _stamp = DateTime.MaxValue;
    private static int _saving;  // writes not done yet: the toggle's value stands, the file is not read back before them

    /// <summary>Tests: kiln.json somewhere else.</summary>
    internal static string? PathOverride;

    private static string KilnJson => PathOverride ?? PlayerLook.KilnJson;

    /// <summary>kiln.json's setting now (true unless <c>"ui": {"overlayMemoryCheck": false}</c>); read again when the file
    /// changes.</summary>
    internal static bool Current()
    {
        lock (Gate)
        {
            var path = KilnJson;
            try
            {
                if (_saving > 0) return _on;
                var stamp = File.Exists(path) ? File.GetLastWriteTimeUtc(path) : DateTime.MinValue;
                if (stamp == _stamp) return _on;
                _on = stamp == DateTime.MinValue || Parse(File.ReadAllText(path));
                _stamp = stamp;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
            return _on;
        }
    }

    /// <summary>KILN_UI_MEMORY_CHECK as kiln.ui reads it (exactly "1" or "0"); null when unset or anything else.</summary>
    internal static bool? Forced(string? env) => env switch { "1" => true, "0" => false, _ => null };

    internal static bool? Forced() => Forced(Environment.GetEnvironmentVariable(EnvName));

    /// <summary>The setting in a kiln.json text: false only for a boolean false in the "ui" section (a broken file, another
    /// type or the key at the top level: on), as native's chat_setting reads it.</summary>
    internal static bool Parse(string json)
    {
        try
        {
            using var doc = JsonDocument.Parse(json, new JsonDocumentOptions { CommentHandling = JsonCommentHandling.Skip, AllowTrailingCommas = true });
            return !(doc.RootElement.ValueKind == JsonValueKind.Object && doc.RootElement.TryGetProperty("ui", out var ui) &&
                     ui.ValueKind == JsonValueKind.Object && ui.TryGetProperty(Key, out var v) && v.ValueKind == JsonValueKind.False);
        }
        catch (JsonException) { return true; }
    }

    /// <summary>The JSON(C) text with <c>ui.overlayMemoryCheck</c> set to <paramref name="on"/>: spliced in place, or the key
    /// (or the section) added; comments and layout kept. Turning it on in a file without the key leaves the file as it is
    /// (on is the default). Throws <see cref="SfEditException"/> for text that is not a JSON object.</summary>
    internal static string Splice(string text, bool on)
    {
        var json = on ? "true" : "false";
        if (text.Trim().Length == 0) return on ? text : "{\n  \"ui\": {\n    \"" + Key + "\": false\n  }\n}\n";
        var root = JsonSpans.Parse(text);
        if (root.Kind != '{') throw new SfEditException("kiln.json is not a JSON object");
        var ui = root.Get("ui");
        if (ui is null || ui.Kind != '{')
        {
            if (on) return text;
            var indent = root.Members.Count > 0 ? JsonSpans.LineIndent(text, root.Members[^1].KeyStart) : "";
            var rendered = ShroudForgePackages.Render(new JsonObject { [Key] = false }, indent, text.Contains("\r\n", StringComparison.Ordinal));
            return ui is null ? JsonSpans.InsertMember(text, root, "ui", rendered) : text[..ui.Start] + rendered + text[ui.End..];
        }
        var v = ui.Get(Key);
        if (v is null) return on ? text : JsonSpans.InsertMember(text, ui, Key, json);
        return text[v.Start..v.End] == json ? text : text[..v.Start] + json + text[v.End..];
    }

    /// <summary>Writes the setting into kiln.json (the rest of the file as it was); null, or what went wrong.</summary>
    internal static string? Save(bool on)
    {
        var path = KilnJson;
        try
        {
            lock (PlayerLook.FileLock)
            {
                var text = File.Exists(path) ? File.ReadAllText(path) : "";
                var updated = Splice(text, on);
                if (updated == text) return null;
                var tmp = path + ".kiln-" + Guid.NewGuid().ToString("N") + ".tmp";
                try
                {
                    using (var f = new FileStream(tmp, FileMode.CreateNew, FileAccess.Write, FileShare.None))
                    {
                        f.Write(new UTF8Encoding(false).GetBytes(updated));
                        f.Flush(flushToDisk: true);
                    }
                    File.Move(tmp, path, overwrite: true);
                }
                finally
                {
                    if (File.Exists(tmp)) File.Delete(tmp);
                }
            }
            return null;
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException or SfEditException or JsonException)
        {
            return e.Message;
        }
    }

    /// <summary>The toggle changed: shown at once, written to kiln.json off the render thread; kiln.ui reads it at the next
    /// game start.</summary>
    internal static void Change(bool on)
    {
        lock (Gate)
        {
            _on = on;
            _stamp = DateTime.MaxValue;  // read the file again once the write is done
            _saving++;
        }
        Task.Run(() =>
        {
            try
            {
                if (Save(on) is { } error) UiEngine.Log(LogLevel.Warn, $"overlay memory check: not saved to kiln.json: {error}");
                else UiEngine.Log(LogLevel.Info, $"overlay memory check: {(on ? "on" : "off")} saved to kiln.json (applies at the next game start)");
            }
            finally
            {
                lock (Gate) _saving--;
            }
        });
    }

    internal static void ResetForTests()
    {
        lock (Gate)
        {
            _on = true;
            _stamp = DateTime.MaxValue;
            _saving = 0;
        }
        PathOverride = null;
    }
}
