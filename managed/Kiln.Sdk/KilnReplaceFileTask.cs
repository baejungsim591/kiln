// SPDX-License-Identifier: MIT
using Microsoft.Build.Framework;

namespace Kiln.Sdk;

/// <summary>
/// Publishes <see cref="Source"/> as <see cref="Destination"/> in one step, over a file that is already there (KilnDeploy's
/// package, copied beside its place first): a rename that replaces (rename(2) on Linux and macOS; MoveFileEx with
/// MOVEFILE_REPLACE_EXISTING on Windows), so a reader of the old package keeps that generation and the next open sees the
/// new one. MSBuild's own Move deletes the old file first; on Windows a reader that still has it open leaves the name taken
/// (delete pending), and the move fails with MSB3677 "Cannot create a file when that file already exists".
/// </summary>
public sealed class KilnReplaceFile : Microsoft.Build.Utilities.Task
{
    [Required] public string Source { get; set; } = "";
    [Required] public string Destination { get; set; } = "";

    public override bool Execute()
    {
        for (var attempt = 1; ; attempt++)
        {
            try
            {
                File.Move(Source, Destination, overwrite: true);
                return true;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException)
            {
                // Windows refuses a replace for a moment while a scan or a reader has the old file open: asked again
                if (attempt < 5 && OperatingSystem.IsWindows())
                {
                    Thread.Sleep(100 * attempt);
                    continue;
                }
                Log.LogError(null, "KILN013", null, Destination, 0, 0, 0, 0, $"cannot put {Source} in place as {Destination}: {e.Message}");
                return false;
            }
        }
    }
}
