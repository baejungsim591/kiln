// SPDX-License-Identifier: MIT
using Microsoft.Build.Framework;

namespace Kiln.Sdk;

/// <summary>
/// Publishes <see cref="Source"/> as <see cref="Destination"/> over a file that is already there (KilnDeploy's package, copied
/// beside its place first), as one rename that replaces: rename(2) on Linux and macOS, MoveFileEx with MOVEFILE_REPLACE_EXISTING
/// on Windows. A reader of the old package keeps that generation, and the next open sees the new one. MSBuild's own Move
/// deletes the old file first, which on Windows leaves its name taken while a reader still has it open: MSB3677, "Cannot create a
/// file when that file already exists". <see cref="Source"/> is used up either way: when it cannot be put in place it is deleted
/// (error KILN013), so a failed deploy leaves the old package and no staged copy.
/// </summary>
public sealed class KilnReplaceFile : Microsoft.Build.Utilities.Task
{
    [Required] public string Source { get; set; } = "";
    [Required] public string Destination { get; set; } = "";

    public override bool Execute()
    {
        try
        {
            try
            {
                File.Move(Source, Destination, overwrite: true);
            }
            catch (Exception e) when (OperatingSystem.IsWindows() && (e is IOException || e is UnauthorizedAccessException) && File.Exists(Source) && File.Exists(Destination))
            {
                SwapAround();
            }
            return true;
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
        {
            Log.LogError(null, "KILN013", null, Destination, 0, 0, 0, 0, $"cannot put {Source} in place as {Destination}: {e.Message}");
            try { File.Delete(Source); } catch (Exception d) when (d is IOException || d is UnauthorizedAccessException) { }
            return false;
        }
    }

    /// <summary>Windows denies a replacing rename while a reader has the old file open, even one that allows deletion (the host
    /// reads packages that way), but it lets such a file be renamed: the old package is renamed aside, the new one takes its
    /// name, the old one is deleted (it goes when its last reader closes it). The old one is put back if the new one cannot move.</summary>
    private void SwapAround()
    {
        var aside = Path.Combine(Path.GetDirectoryName(Path.GetFullPath(Destination))!, "." + Guid.NewGuid() + ".old");
        File.Move(Destination, aside);
        try
        {
            File.Move(Source, Destination);
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
        {
            try
            {
                File.Move(aside, Destination);
            }
            catch (Exception back) when (back is IOException || back is UnauthorizedAccessException)
            {
                throw new IOException($"{e.Message} The previous package could not be put back either: it is at {aside}; rename it to {Path.GetFileName(Destination)} ({back.Message})", e);
            }
            throw;
        }
        try
        {
            // a read-only package can be renamed but not deleted on Windows
            File.SetAttributes(aside, File.GetAttributes(aside) & ~FileAttributes.ReadOnly);
            File.Delete(aside);
        }
        catch (Exception e) when (e is IOException || e is UnauthorizedAccessException)
        {
            Log.LogWarning(null, "KILN013", null, aside, 0, 0, 0, 0, $"the previous package of {Destination} is still at {aside}: delete it ({e.Message})");
        }
    }
}
