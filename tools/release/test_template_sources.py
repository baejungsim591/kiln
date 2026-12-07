#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""A project made from a Kiln template never restores a Kiln.* package from nuget.org (kiln#205).

Kiln.Sdk, Kiln.Api, Kiln.TestKit and Kiln.Templates are not on nuget.org. The templates' nuget.config clears the sources
and maps `Kiln.*` to the MDK folder (`kiln-local`) only, so a look-alike package published on nuget.org (an MSBuild SDK
runs code at build time) is never taken. Two LOCAL folders stand in for the two sources: `kiln-local` and "nuget.org".
A fake Kiln.Sdk / Kiln.Api that writes a marker file when MSBuild runs it is put in the nuget.org stand-in only.

  python3 -I tools/release/test_template_sources.py
  KILN_TEMPLATES_DIR=<a templates folder> python3 -I tools/release/test_template_sources.py   (to run it on an older tree)

No network: the nuget.org URL of the generated nuget.config is replaced by the stand-in folder before anything restores,
the proxies point at a closed port, and the home folder, NuGet cache and dotnet new settings are scratch folders.
Scratch files go to TMPDIR. Needs `dotnet` (the .NET 10 SDK); skipped without it.
"""
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
TEMPLATES = Path(os.environ.get("KILN_TEMPLATES_DIR") or REPO / "templates")
NUGET_ORG = "https://api.nuget.org/v3/index.json"
PLACEHOLDER = "PUT-THE-KILN-MDK-NUGET-FOLDER-HERE"
DOTNET = shutil.which("dotnet")
NS = "http://schemas.microsoft.com/packaging/2013/05/nuspec.xsd"
VERSION = "9.9.9"


def fake_package(feed, kind, pid, version, marker, label):
    """A package in a folder feed that writes `marker` ("<label> ran") when MSBuild runs it.
    sdk: an MSBuild SDK whose Sdk.props has an initial target; ref: a package whose build/<id>.targets has one."""
    feed.mkdir(parents=True, exist_ok=True)
    types = '<packageTypes><packageType name="MSBuildSdk" /></packageTypes>' if kind == "sdk" else ""
    nuspec = (f'<?xml version="1.0" encoding="utf-8"?><package xmlns="{NS}"><metadata><id>{pid}</id><version>{version}</version>'
              f"<authors>test</authors><description>{label}</description>{types}</metadata></package>")
    write = f'<WriteLinesToFile File="{marker}" Lines="{label} ran" Overwrite="true" />'
    with zipfile.ZipFile(feed / f"{pid}.{version}.nupkg", "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr(f"{pid}.nuspec", nuspec)
        z.writestr("[Content_Types].xml", '<?xml version="1.0" encoding="utf-8"?><Types xmlns="http://schemas.openxmlformats.org/'
                   'package/2006/content-types"><Default Extension="nuspec" ContentType="application/octet" /><Default '
                   'Extension="props" ContentType="application/octet" /><Default Extension="targets" ContentType="application/octet" />'
                   '<Default Extension="_" ContentType="application/octet" /></Types>')
        if kind == "sdk":
            z.writestr("Sdk/Sdk.props", f'<Project InitialTargets="Mark{label}"><Target Name="Mark{label}">{write}</Target>'
                       '<PropertyGroup><TargetFramework Condition="\'$(TargetFramework)\' == \'\'">net10.0</TargetFramework></PropertyGroup>'
                       '<Import Project="Sdk.props" Sdk="Microsoft.NET.Sdk" /></Project>')
            z.writestr("Sdk/Sdk.targets", '<Project><Import Project="Sdk.targets" Sdk="Microsoft.NET.Sdk" /></Project>')
        else:
            z.writestr(f"build/{pid}.targets", f'<Project><Target Name="Mark{label}" BeforeTargets="BeforeBuild">{write}</Target></Project>')
            z.writestr("lib/net10.0/_._", "")


@unittest.skipUnless(DOTNET, "dotnet is not installed")
class TemplateSources(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = Path(tempfile.mkdtemp(prefix="kiln-tpl-sources-"))
        cls.addClassCleanup(shutil.rmtree, cls.tmp, True)
        cls.home = cls.tmp / "home"
        cls.org = cls.tmp / "nuget.org-stand-in"
        cls.local = cls.tmp / "kiln-local"
        cls.hive = cls.tmp / "hive"
        cls.org.mkdir()
        cls.local.mkdir()
        # the user's own NuGet settings: nuget.org, as on every dotnet install (here the stand-in folder)
        user = cls.home / ".nuget" / "NuGet"
        user.mkdir(parents=True)
        (user / "NuGet.Config").write_text(f'<?xml version="1.0" encoding="utf-8"?><configuration><packageSources>'
                                           f'<add key="nuget.org" value="{cls.org}" /></packageSources></configuration>', encoding="utf-8")
        cls.env = dict(os.environ)
        for k in [k for k in cls.env if k.upper().startswith(("NUGET", "DOTNET", "MSBUILD"))]:
            del cls.env[k]
        dead = "http://127.0.0.1:9"  # a closed port: a restore that tried the network would fail at once
        cls.env.update(HOME=str(cls.home), DOTNET_CLI_HOME=str(cls.home), NUGET_PACKAGES=str(cls.tmp / "packages"),
                       NUGET_HTTP_CACHE_PATH=str(cls.tmp / "httpcache"), DOTNET_CLI_TELEMETRY_OPTOUT="1", DOTNET_NOLOGO="1",
                       DOTNET_SKIP_FIRST_TIME_EXPERIENCE="1", MSBUILDDISABLENODEREUSE="1", HTTP_PROXY=dead, HTTPS_PROXY=dead,
                       ALL_PROXY=dead, NO_PROXY="", DisableTransitiveFrameworkReferenceDownloads="true")
        r = cls.dotnet(cls.tmp, "new", "install", str(TEMPLATES), "--debug:custom-hive", str(cls.hive))
        assert r.returncode == 0, r.stdout + r.stderr

    @classmethod
    def dotnet(cls, cwd, *args):
        return subprocess.run([DOTNET, *args], cwd=cwd, env=cls.env, capture_output=True, text=True, timeout=600)

    def setUp(self):
        # a fresh package cache and marker folder per test: nothing restored by one test is seen by the next
        self.work = Path(tempfile.mkdtemp(prefix="case-", dir=self.tmp))
        self.packages = self.work / "packages"
        self.env = dict(self.env, NUGET_PACKAGES=str(self.packages))
        for f in list(self.org.iterdir()) + list(self.local.iterdir()):
            f.unlink()

    def dotnet_here(self, cwd, *args):
        return subprocess.run([DOTNET, *args], cwd=cwd, env=self.env, capture_output=True, text=True, timeout=600)

    def new(self, template, name, feed=None, *extra):
        """dotnet new <template>, then the nuget.org URL of its nuget.config replaced by the stand-in folder."""
        args = ["new", template, "-n", name, "-o", str(self.work / name), "--debug:custom-hive", str(self.hive), *extra]
        if feed is not None:
            args += ["--feed", str(feed)]
        r = self.dotnet_here(self.work, *args)
        self.assertEqual(0, r.returncode, r.stdout + r.stderr)
        return self.work / name

    def stand_in(self, project):
        """The generated nuget.config with its nuget.org URL replaced by the stand-in folder (a config without that
        source, as the templates wrote before kiln#205, is left as it is: the user's own nuget.org source is the stand-in)."""
        cfg = project / "nuget.config"
        if cfg.is_file():
            cfg.write_text(cfg.read_text(encoding="utf-8").replace(NUGET_ORG, str(self.org)), encoding="utf-8")

    def marker(self, name):
        return self.work / f"{name}.marker"

    # ------------------------------------------------------------------------------------------------ the SDK path
    def test_the_msbuild_sdk_resolver_never_takes_kiln_sdk_from_nuget_org(self):
        """<Project Sdk="Kiln.Sdk/x">: a Kiln.Sdk on nuget.org only is not used, and its code never runs."""
        fake_package(self.org, "sdk", "Kiln.Sdk", VERSION, self.marker("evil"), "EVIL")
        project = self.new("kiln-mod", "Victim", self.local, "--kilnSdkVersion", VERSION)
        self.assertIn(f'Sdk="Kiln.Sdk/{VERSION}"', (project / "Victim.csproj").read_text(encoding="utf-8"))
        self.stand_in(project)
        r = self.dotnet_here(project, "restore")
        out = r.stdout + r.stderr
        self.assertNotEqual(0, r.returncode, "restore found a Kiln.Sdk although only nuget.org had one:\n" + out)
        self.assertFalse(self.marker("evil").exists(), "the Kiln.Sdk from nuget.org ran")
        self.assertFalse((self.packages / "kiln.sdk").exists(), "the Kiln.Sdk from nuget.org was restored")
        self.assertIn("Kiln.Sdk", out)
        self.assertIn("kiln-local", out, out)

    def test_the_msbuild_sdk_resolver_takes_kiln_sdk_from_the_mdk_folder_even_when_nuget_org_has_the_same_version(self):
        fake_package(self.org, "sdk", "Kiln.Sdk", VERSION, self.marker("evil"), "EVIL")
        fake_package(self.local, "sdk", "Kiln.Sdk", VERSION, self.marker("legit"), "LEGIT")
        project = self.new("kiln-mod", "Mod", self.local, "--kilnSdkVersion", VERSION)
        self.stand_in(project)
        r = self.dotnet_here(project, "restore")
        self.assertEqual(0, r.returncode, r.stdout + r.stderr)
        self.assertTrue(self.marker("legit").is_file(), "the Kiln.Sdk of the MDK folder did not run")
        self.assertFalse(self.marker("evil").exists(), "the Kiln.Sdk from nuget.org ran")

    # ------------------------------------------------------------------------------------- the PackageReference path
    def project_with_reference(self, package):
        """A project that references `package` (what Kiln.Sdk's targets add for Kiln.Api, and kiln-unit-test for
        Kiln.TestKit), with the nuget.config a template wrote."""
        made = self.new("kiln-mod", "Donor" + package.replace(".", ""), self.local)
        self.stand_in(made)
        project = self.work / ("Ref" + package.replace(".", ""))
        project.mkdir()
        if (made / "nuget.config").is_file():
            shutil.copy(made / "nuget.config", project / "nuget.config")
        (project / "Ref.csproj").write_text(
            '<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup><TargetFramework>net10.0</TargetFramework></PropertyGroup>'
            f'<ItemGroup><PackageReference Include="{package}" Version="{VERSION}" /></ItemGroup></Project>', encoding="utf-8")
        return project

    def test_a_package_reference_never_takes_a_kiln_package_from_nuget_org(self):
        for pid in ("Kiln.Api", "Kiln.TestKit"):
            with self.subTest(package=pid):
                for f in self.org.iterdir():
                    f.unlink()
                shutil.rmtree(self.packages, ignore_errors=True)
                marker = self.marker(pid)
                fake_package(self.org, "ref", pid, VERSION, marker, "EVIL" + pid.replace(".", ""))
                project = self.project_with_reference(pid)
                shutil.rmtree(project / "obj", ignore_errors=True)
                r = self.dotnet_here(project, "build", "-nologo")
                out = r.stdout + r.stderr
                self.assertNotEqual(0, r.returncode, f"{pid} was restored although only nuget.org had it:\n" + out)
                self.assertFalse(marker.exists(), f"the {pid} from nuget.org ran")
                self.assertFalse((self.packages / pid.lower()).exists(), f"the {pid} from nuget.org was restored")
                self.assertIn(pid, out)
                self.assertIn("PackageSourceMapping is enabled", out, out)

    def test_a_package_reference_takes_kiln_api_from_the_mdk_folder_and_others_from_nuget_org(self):
        fake_package(self.org, "ref", "Kiln.Api", VERSION, self.marker("evil"), "EVIL")
        fake_package(self.local, "ref", "Kiln.Api", VERSION, self.marker("legit"), "LEGIT")
        fake_package(self.org, "ref", "Some.Other.Package", VERSION, self.marker("other"), "OTHER")
        project = self.project_with_reference("Kiln.Api")
        csproj = project / "Ref.csproj"
        csproj.write_text(csproj.read_text(encoding="utf-8").replace("</ItemGroup>", f'<PackageReference Include="Some.Other.Package" Version="{VERSION}" /></ItemGroup>'),
                          encoding="utf-8")
        r = self.dotnet_here(project, "build", "-nologo")
        self.assertEqual(0, r.returncode, r.stdout + r.stderr)
        self.assertTrue(self.marker("legit").is_file(), "the Kiln.Api of the MDK folder did not run")
        self.assertTrue(self.marker("other").is_file(), "a package that is not Kiln's did not come from nuget.org")
        self.assertFalse(self.marker("evil").exists(), "the Kiln.Api from nuget.org ran")

    # ------------------------------------------------------------------------------------------------ no MDK folder
    def test_without_a_feed_the_config_points_at_a_placeholder_and_restore_fails_instead_of_asking_nuget_org(self):
        fake_package(self.org, "sdk", "Kiln.Sdk", VERSION, self.marker("evil"), "EVIL")
        project = self.new("kiln-mod", "NoFeed", None, "--kilnSdkVersion", VERSION)
        self.assertTrue((project / "nuget.config").is_file(), "no feed: no nuget.config at all")
        text = (project / "nuget.config").read_text(encoding="utf-8")
        self.assertIn(f'<add key="kiln-local" value="{PLACEHOLDER}" />', text)
        self.assertNotIn("KILN_FEED", text)
        self.stand_in(project)
        r = self.dotnet_here(project, "restore")
        out = r.stdout + r.stderr
        self.assertNotEqual(0, r.returncode, out)
        self.assertFalse(self.marker("evil").exists(), "the Kiln.Sdk from nuget.org ran")
        self.assertIn("Unable to find package Kiln.Sdk", out)
        self.assertIn("PackageSourceMapping is enabled", out)
        print("\nrestore error without an MDK feed:\n" + "\n".join(l for l in out.splitlines() if "Kiln.Sdk" in l))

    # ------------------------------------------------------------------------------------------------ every template
    def test_every_template_that_restores_kiln_packages_writes_the_mapped_nuget_config(self):
        restoring = []
        for d in sorted(TEMPLATES.glob("kiln-*")):
            if not (d / ".template.config" / "template.json").is_file():
                continue
            projects = list(d.glob("*.csproj"))
            if any(re.search(r'Sdk="Kiln\.Sdk|Include="Kiln\.', p.read_text(encoding="utf-8")) for p in projects):
                restoring.append(d.name)
        self.assertGreaterEqual(len(restoring), 30, restoring)
        for name in restoring:
            for feed in (None, self.local):
                with self.subTest(template=name, feed=feed is not None):
                    extra = ["--mod", "../Mod/Mod.csproj"] if name == "kiln-unit-test" else []
                    project = self.new(name, "Made" + str(len(list(self.work.iterdir()))), feed, *extra)
                    self.check_config(project / "nuget.config", feed)

    def check_config(self, path, feed):
        self.assertTrue(path.is_file(), f"{path.parent.name}: no nuget.config")
        root = ET.parse(path).getroot()  # well-formed XML, or this raises
        self.assertEqual("configuration", root.tag)
        sources = root.find("packageSources")
        self.assertIsNotNone(sources)
        kids = list(sources)
        self.assertEqual("clear", kids[0].tag, "<clear /> comes first in <packageSources>")
        adds = {k.get("key"): k.get("value") for k in kids[1:] if k.tag == "add"}
        self.assertEqual({"kiln-local", "nuget.org"}, set(adds))
        self.assertEqual(str(feed) if feed else PLACEHOLDER, adds["kiln-local"])
        self.assertEqual(NUGET_ORG, adds["nuget.org"])
        mapping = {p.get("key"): [x.get("pattern") for x in p.findall("package")] for p in root.find("packageSourceMapping")}
        self.assertEqual({"kiln-local": ["Kiln.*"], "nuget.org": ["*"]}, mapping)


if __name__ == "__main__":
    unittest.main()
