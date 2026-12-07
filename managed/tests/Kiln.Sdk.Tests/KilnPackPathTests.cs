// SPDX-License-Identifier: MIT
// KilnPack's zip folder (0.2.0-dev.32.17, Kiln Shaper's M8 report): KilnPackageOutputPath's default was made from the relative
// OutDir while the project was evaluated, so it resolved against the shell's folder: `dotnet build -t:KilnPack /abs/Mod.csproj`
// from anywhere but the project folder wrote <shell folder>/bin/Release/<id>-<version>.zip. The zip now goes next to the
// project's own output folder, and a relative KilnPackageOutputPath is relative to the project folder, wherever the build runs
// from. Kiln.Mod.targets runs on a stub project (its Build and KilnManifest stand in for the compiler and the manifest task).
using System.IO.Compression;
using Xunit;

namespace Kiln.SdkTests;

public sealed class KilnPackPathTests
{
    private static string Targets => Path.Combine(AppContext.BaseDirectory, "Kiln.Mod.targets");

    /// <summary>A mod project in <c>&lt;root&gt;/mod</c> with a built output folder (relative OutDir, as Microsoft.NET.Sdk sets
    /// it), packed from <c>&lt;root&gt;/elsewhere</c> by its absolute path. Returns every zip under the root afterwards.</summary>
    private static (int Code, string Output, string Mod, string Elsewhere, string[] Zips) Pack(string root, params string[] args)
    {
        var mod = Path.Combine(root, "mod");
        var elsewhere = Path.Combine(root, "elsewhere");
        Directory.CreateDirectory(Path.Combine(mod, "bin", "Release", "net10.0"));
        Directory.CreateDirectory(elsewhere);
        File.WriteAllText(Path.Combine(mod, "bin", "Release", "net10.0", "PackStub.dll"), "stub");
        var output = Path.Combine(mod, "bin", "Release", "net10.0");
        File.WriteAllText(Path.Combine(output, "kiln.mod.json"), "{}");
        Directory.CreateDirectory(Path.Combine(output, "blocks", "generated"));
        File.WriteAllText(Path.Combine(output, "blocks", "generated", "pack-stub.json"), "baked");
        Directory.CreateDirectory(Path.Combine(output, "assets", "cooked"));
        File.WriteAllText(Path.Combine(output, "assets", "cooked", "private.bin"), "local game data");
        File.WriteAllText(Path.Combine(mod, "stub.proj"), $"""
            <Project>
              <PropertyGroup>
                <AssemblyName>PackStub</AssemblyName>
                <KilnRepoMode>true</KilnRepoMode>
                <KilnRepoRoot>{root}/</KilnRepoRoot>
                <OutDir>bin/Release/net10.0/</OutDir>
                <IntermediateOutputPath>obj/Release/net10.0/</IntermediateOutputPath>
                <KilnModApiVersion>0.2</KilnModApiVersion>
                <KilnWrites>false</KilnWrites>
                <KilnPrograms>false</KilnPrograms>
              </PropertyGroup>
              <Import Project="{Targets}" />
              <Target Name="Build" />
              <Target Name="KilnManifest">
                <PropertyGroup>
                  <KilnResolvedModId>pack-stub</KilnResolvedModId>
                  <KilnResolvedModVersion>1.2.3</KilnResolvedModVersion>
                </PropertyGroup>
              </Target>
            </Project>
            """);
        // KilnDeploy runs the SDK's KilnReplaceFile task: the built Kiln.Sdk.Tasks.dll beside this test
        var (code, text) = StubMsBuild.RunIn(elsewhere, Path.Combine(mod, "stub.proj"), ["-t:KilnPack", $"-p:_KilnTasksDir={AppContext.BaseDirectory}", .. args]);
        return (code, text, mod, elsewhere, Directory.GetFiles(root, "*.kiln", SearchOption.AllDirectories).Select(Path.GetFullPath).ToArray());
    }

    private static void InRoot(Action<string> body)
    {
        var root = Directory.CreateTempSubdirectory("kiln-pack-path-").FullName;
        try
        {
            body(root);
        }
        finally
        {
            Directory.Delete(root, true);
        }
    }

    [Fact]
    public void The_zip_goes_next_to_the_projects_output_folder_whatever_folder_the_build_runs_from()
    {
        InRoot(root =>
        {
            var (code, output, mod, _, zips) = Pack(root);
            Assert.True(code == 0, output);
            var expected = Path.GetFullPath(Path.Combine(mod, "bin", "Release", "pack-stub-1.2.3.kiln"));
            Assert.Equal([expected], zips);  // nothing under the shell's folder
            using var zip = ZipFile.OpenRead(expected);
            Assert.Contains(zip.Entries, e => e.FullName.Replace('\\', '/') == "PackStub.dll");
            Assert.Contains(zip.Entries, e => e.FullName == "kiln.mod.json");
            Assert.Contains(zip.Entries, e => e.FullName == "blocks/generated/pack-stub.json");
            Assert.DoesNotContain(zip.Entries, e => e.FullName.StartsWith("assets/cooked/", StringComparison.Ordinal));
            using var release = ZipFile.OpenRead(Path.ChangeExtension(expected, ".zip"));
            var package = Assert.Single(release.Entries);
            Assert.Equal(Path.GetFileName(expected), package.FullName);
            using var contents = new MemoryStream();
            using (var input = package.Open()) input.CopyTo(contents);
            Assert.Equal(File.ReadAllBytes(expected), contents.ToArray());
            Assert.Contains(expected, output);  // the build's last line names where it went

            // kiln pack queries this evaluated property, then appends <id>-<version>.zip (kiln-cli/src/build.rs).
            var (propCode, propOutput) = StubMsBuild.RunIn(Path.Combine(root, "elsewhere"), Path.Combine(mod, "stub.proj"),
                "-getProperty:KilnPackageOutputPath");
            Assert.True(propCode == 0, propOutput);
            Assert.Equal(expected, Path.GetFullPath(Path.Combine(propOutput.Trim(), "pack-stub-1.2.3.kiln")));
        });
    }

    [Fact]
    public void An_absolute_OutDir_keeps_the_default_zip_next_to_that_output_folder()
    {
        InRoot(root =>
        {
            var outDir = Path.Combine(root, "mod", "bin", "Release", "net10.0") + Path.DirectorySeparatorChar;
            var (code, output, mod, _, zips) = Pack(root, $"-p:OutDir={outDir}");
            Assert.True(code == 0, output);
            Assert.Equal([Path.GetFullPath(Path.Combine(mod, "bin", "Release", "pack-stub-1.2.3.kiln"))], zips);
        });
    }

    [Theory]
    [InlineData("dist")]
    [InlineData("dist/")]
    [InlineData(@"dist\")]
    [InlineData(@"dist\nested\..\")]
    public void A_relative_KilnPackageOutputPath_is_relative_to_the_project_folder(string path)
    {
        InRoot(root =>
        {
            var (code, output, mod, _, zips) = Pack(root, $"-p:KilnPackageOutputPath={path}");
            Assert.True(code == 0, output);
            Assert.Equal([Path.GetFullPath(Path.Combine(mod, "dist", "pack-stub-1.2.3.kiln"))], zips);
        });
    }

    [Theory]
    [InlineData("")]
    [InlineData("/")]
    [InlineData(@"\")]
    public void An_absolute_KilnPackageOutputPath_is_used_as_given(string suffix)
    {
        InRoot(root =>
        {
            var target = Path.Combine(root, "packages with spaces");
            var (code, output, _, _, zips) = Pack(root, $"-p:KilnPackageOutputPath={target}{suffix}");
            Assert.True(code == 0, output);
            Assert.Equal([Path.GetFullPath(Path.Combine(target, "pack-stub-1.2.3.kiln"))], zips);
        });
    }
    [Theory]
    [InlineData(false)]
    [InlineData(true)]
    public void Deploy_keeps_folders_by_default_and_can_replace_one_package(bool package)
    {
        InRoot(root =>
        {
            var mods = Directory.CreateDirectory(Path.Combine(root, "server", "kiln", "mods")).FullName;
            var folder = Directory.CreateDirectory(Path.Combine(mods, "pack-stub")).FullName;
            File.WriteAllText(Path.Combine(folder, "keep.txt"), "dev folder");
            File.WriteAllText(Path.Combine(folder, "kiln.mod.json"), "{}");
            var installed = Path.Combine(mods, "pack-stub.kiln");
            File.WriteAllText(installed, "previous package");
            using var previous = new StreamReader(new FileStream(installed, FileMode.Open, FileAccess.Read, FileShare.ReadWrite | FileShare.Delete));
            var (code, output, mod, _, _) = Pack(root, "-v:diag", "-t:KilnDeploy", $"-p:KilnModsDir={mods}",
                $"-p:KilnDeployPackage={package.ToString().ToLowerInvariant()}", "-p:KilnReload=true");
            Assert.True(code == 0, output);
            Assert.Equal("dev folder", File.ReadAllText(Path.Combine(folder, "keep.txt")));
            Assert.Equal("reload pack-stub" + Environment.NewLine,
                File.ReadAllText(Path.Combine(mods, "..", "control", "deploy-pack-stub.cmd")));
            if (package)
            {
                Assert.Contains("Task \"KilnReplaceFile\"", output); // publish only after the staging copy has finished, by a replacing rename
                Assert.Equal("previous package", previous.ReadToEnd()); // readers see one complete generation
                using var zip = ZipFile.OpenRead(installed);
                Assert.Contains(zip.Entries, e => e.FullName == "kiln.mod.json");
                Assert.Contains(zip.Entries, e => e.FullName == "blocks/generated/pack-stub.json");
                Assert.False(File.Exists(Path.Combine(folder, "PackStub.dll")));
                Assert.Contains("folder wins", output);
            }
            else
            {
                Assert.True(File.Exists(Path.Combine(folder, "PackStub.dll")));
                Assert.Equal("previous package", File.ReadAllText(installed));
            }
        });
    }

}
