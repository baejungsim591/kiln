// SPDX-License-Identifier: MIT
// The SDK's KilnReplaceFile task (KilnDeploy's package publish), run in-process: it replaces the old package, leaves no
// staged copy or set-aside file behind, and reports KILN013 when it cannot.
using System.Collections;
using Kiln.Sdk;
using Microsoft.Build.Framework;
using Xunit;

namespace Kiln.SdkTests;

public sealed class ReplaceFileTaskTests
{
    private sealed class Engine : IBuildEngine
    {
        public readonly List<BuildErrorEventArgs> Errors = [];
        public readonly List<BuildWarningEventArgs> Warnings = [];
        public bool ContinueOnError => false;
        public int LineNumberOfTaskNode => 0;
        public int ColumnNumberOfTaskNode => 0;
        public string ProjectFileOfTaskNode => "ReplaceFileTaskTests";
        public bool BuildProjectFile(string projectFileName, string[] targetNames, IDictionary globalProperties, IDictionary targetOutputs) => false;
        public void LogCustomEvent(CustomBuildEventArgs e) { }
        public void LogErrorEvent(BuildErrorEventArgs e) => Errors.Add(e);
        public void LogMessageEvent(BuildMessageEventArgs e) { }
        public void LogWarningEvent(BuildWarningEventArgs e) => Warnings.Add(e);
    }

    private static void InDir(Action<string> body)
    {
        var dir = Directory.CreateDirectory(Path.Combine(Path.GetTempPath(), "kiln-replace-" + Guid.NewGuid().ToString("N"))).FullName;
        try { body(dir); }
        finally
        {
            foreach (var f in Directory.EnumerateFiles(dir, "*", SearchOption.AllDirectories)) File.SetAttributes(f, FileAttributes.Normal);
            Directory.Delete(dir, true);
        }
    }

    [Fact]
    public void A_read_only_package_is_replaced_and_nothing_is_left_beside_it()
    {
        InDir(dir =>
        {
            var staged = Path.Combine(dir, ".staged.tmp");
            var installed = Path.Combine(dir, "mod.kiln");
            File.WriteAllText(staged, "new");
            File.WriteAllText(installed, "old");
            File.SetAttributes(installed, FileAttributes.ReadOnly);
            var engine = new Engine();
            Assert.True(new KilnReplaceFile { BuildEngine = engine, Source = staged, Destination = installed }.Execute());
            Assert.Equal("new", File.ReadAllText(installed));
            Assert.Empty(engine.Warnings);
            Assert.Equal([installed], Directory.GetFiles(dir));
        });
    }

    [Fact]
    public void A_package_that_cannot_be_put_in_place_is_KILN013_and_the_staged_copy_goes()
    {
        InDir(dir =>
        {
            var staged = Path.Combine(dir, ".staged.tmp");
            var installed = Directory.CreateDirectory(Path.Combine(dir, "mod.kiln")).FullName; // a folder holds the name
            File.WriteAllText(staged, "new");
            var engine = new Engine();
            Assert.False(new KilnReplaceFile { BuildEngine = engine, Source = staged, Destination = installed }.Execute());
            Assert.Equal("KILN013", Assert.Single(engine.Errors).Code);
            Assert.True(Directory.Exists(installed));
            Assert.Empty(Directory.GetFiles(dir));
        });
    }
}
