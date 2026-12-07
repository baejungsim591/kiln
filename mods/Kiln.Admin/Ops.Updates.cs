// SPDX-License-Identifier: MIT
using System.Text.Json.Nodes;

namespace Kiln.Admin;

/// <summary>Staged updates (docs/kiln/staged-updates.md, admin-protocol.md section 8): update_list, update_stage,
/// update_remove (0.2.0-dev.31.31), update_cancel, update_rollback. The work is Staging's; the next server start applies what is staged (the proxy for
/// Kiln, kiln-core for mods). Server only.</summary>
internal static partial class Ops
{
    /// <summary>The kiln folder next to the server's exe, where the next start applies kiln/staged (not the data directory's
    /// grandparent: a profile may keep the mods' data elsewhere).</summary>
    private static string KilnFolder => Staging.KilnFolderOf(Environment.ProcessPath, DataDirectory);

    /// <summary>A game client (one that hosts a session runs server mods) never applies kiln/staged.</summary>
    private static bool DedicatedServer => global::Kiln.Mods.Side == ModSide.Server;

    /// <summary>Canceled when Kiln.Admin unloads: a staging copy in progress stops and its .stage-* folder goes.</summary>
    internal static CancellationTokenSource UpdatesCancel { get; set; } = new();

    static partial void RegisterUpdates(Bridge bridge, Logger log)
    {
        Staging.Warn = log.Warn;  // (0.2.0-dev.32.25) the one line for installed packages Kiln.Host's reader seam cannot read
        // off the tick thread: it reads every installed .kiln's manifest (0.2.0-dev.32.25)
        bridge.RegisterAsync("update_list", _ =>
        {
            var kiln = KilnFolder;
            return Task.Run<JsonNode?>(() => Guard(() => Staging.List(kiln)));
        });
        // {kind: "mod" | "kiln", source (a folder under kiln/staged/incoming; a mod may be one .kiln file there, 0.2.0-dev.32.25),
        //  id?, folder?, files? [{path, sha256}], label?, sha256? (a Kiln bundle's zip, for the receipt), by?}: copied and hashed
        //  off the tick thread
        bridge.RegisterAsync("update_stage", async req =>
        {
            Guard(() =>
            {
                Staging.ServerOnly(DedicatedServer);
                return 0;
            });
            var kind = req["kind"]?.GetValue<string>();
            var source = req["source"]?.GetValue<string>();
            var label = req["label"]?.GetValue<string>();
            var by = By(req);
            var expect = ExpectedFiles(req);
            var kiln = KilnFolder;
            var token = UpdatesCancel.Token;
            var result = kind switch
            {
                "mod" => await Task.Run(() => Guard(() => Staging.StageMod(kiln, source, req["id"]?.GetValue<string>(), req["folder"]?.GetValue<string>(),
                    expect, label, by, token)), token),
                "kiln" => await Task.Run(() => Guard(() => Staging.StageKiln(kiln, source, expect, label, req["sha256"]?.GetValue<string>(), by, token,
                    running: Game.KilnVersion)), token),
                _ => throw new AdminError("kind must be \"mod\" or \"kiln\""),
            };
            log.Info($"update staged for the next start: {result["unit"]} {result["staged"]?["version"]} ({by}{(label is null ? "" : ", " + label)})");
            return result;
        });
        // {folder (a folder or, 0.2.0-dev.32.25, a .kiln file under kiln/mods or kiln/disabled/kiln), id? (must be its
        // manifest's), label?, by?}: it goes at the next start,
        // kept for one rollback (0.2.0-dev.31.31); nothing is removed while the server runs. Off the tick thread: it lists the
        // folder's files (the paths the kept copy will have)
        bridge.RegisterAsync("update_remove", async req =>
        {
            Guard(() =>
            {
                Staging.ServerOnly(DedicatedServer);
                return 0;
            });
            var folder = req["folder"]?.GetValue<string>();
            var id = req["id"]?.GetValue<string>();
            var label = req["label"]?.GetValue<string>();
            var by = By(req);
            var kiln = KilnFolder;
            var token = UpdatesCancel.Token;
            var result = await Task.Run(() => Guard(() => Staging.StageRemove(kiln, folder, id, label, by)), token);
            log.Info($"removal staged for the next start: {result["unit"]} {result["staged"]?["from"]} ({by}{(label is null ? "" : ", " + label)})");
            return result;
        });
        bridge.Register("update_cancel", req =>
        {
            var r = Guard(() => Staging.Cancel(KilnFolder, req["unit"]?.GetValue<string>()));
            log.Info($"staged change canceled: {r["unit"]} ({string.Join(", ", (r["canceled"] as JsonArray ?? []).Select(x => x?.ToString()))}; {By(req)})");
            return r;
        });
        bridge.Register("update_rollback", req =>
        {
            var by = By(req);
            var r = Guard(() =>
            {
                Staging.ServerOnly(DedicatedServer);
                return Staging.Rollback(KilnFolder, req["unit"]?.GetValue<string>(), by);
            });
            log.Info($"rollback requested for the next start: {r["unit"]} to {r["to"]} ({by})");
            return r;
        });
    }

    private static Dictionary<string, string>? ExpectedFiles(JsonObject req)
    {
        if (req["files"] is null) return null;
        if (req["files"] is not JsonArray a) throw new AdminError("files must be a list of {path, sha256}");
        var d = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (var f in a)
        {
            var path = f?["path"]?.GetValue<string>();
            var sha = f?["sha256"]?.GetValue<string>();
            if (string.IsNullOrEmpty(path) || sha is not { Length: 64 }) throw new AdminError("files: each entry needs path and a 64-digit sha256");
            if (!d.TryAdd(path, sha.ToLowerInvariant())) throw new AdminError($"files: {path} twice");
        }
        return d;
    }

    private static T Guard<T>(Func<T> op)
    {
        try
        {
            return op();
        }
        catch (StagingError e)
        {
            throw new AdminError(e.Message);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException)
        {
            throw new AdminError("the staged files could not be written or read: " + e.Message);
        }
    }
}
