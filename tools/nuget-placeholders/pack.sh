#!/usr/bin/env bash
# Packs the name-reservation placeholders for nuget.org: one empty package per Kiln MDK package id, version 0.0.0-placeholder
# (Kiln.Sdk, Kiln.Api, Kiln.TestKit, Kiln.Templates; the real ones ship with the MDK, never from nuget.org). Each package holds
# only its .nuspec and README.md: no build/, buildTransitive/, Sdk/, lib/ or tools/ content, and no dependencies. Nothing
# here touches the network: there is nothing to restore.
#   tools/nuget-placeholders/pack.sh [output folder]     (default: this folder; *.nupkg is ignored by git)
# The packs are checked after they are made (the exact file list, the nuspec fields, no dependencies, the README) and the
# script fails if anything is off. It never uploads: .github/workflows/nuget-publish.yml does that, or see UPLOAD.md.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
ids=(Kiln.Sdk Kiln.Api Kiln.TestKit Kiln.Templates)
version=0.0.0-placeholder
for tool in dotnet python3; do
  command -v "$tool" >/dev/null || { echo "pack: $tool is not on PATH" >&2; exit 2; }
done
mkdir -p "${1:-$here}"
out=$(cd "${1:-$here}" && pwd)

# Packed from a copy, so the sources stay clean (no bin/ or obj/ next to them).
work=$(mktemp -d "${TMPDIR:-/tmp}/kiln-placeholders.XXXXXX")
trap 'rm -rf "$work"' EXIT
cp "$here/README.md" "$work/"
export DOTNET_NOLOGO=1 DOTNET_CLI_TELEMETRY_OPTOUT=1 DOTNET_SKIP_FIRST_TIME_EXPERIENCE=1
for id in "${ids[@]}"; do
  mkdir "$work/$id"
  cp "$here/$id/$id.csproj" "$work/$id/"
  dotnet pack "$work/$id/$id.csproj" -c Release -o "$work/nupkg" --nologo -v:q -p:ContinuousIntegrationBuild=true
done

python3 -I - "$work/nupkg" "$here/README.md" "$version" "${ids[@]}" <<'PY'
import hashlib, re, sys, zipfile
folder, readme_path, version, *ids = sys.argv[1:]
readme = open(readme_path, "rb").read()
reserved = [l for l in readme.decode().splitlines() if l.startswith("This name is reserved for Kiln (Frostdev).")]
if len(reserved) != 1:
    sys.exit("pack: README.md must hold the 'This name is reserved for Kiln (Frostdev). ...' line exactly once")
bad = []
for id in ids:
    path = f"{folder}/{id}.{version}.nupkg"
    with zipfile.ZipFile(path) as z:
        names = z.namelist()
        # the whole file list: the package's plumbing, the nuspec and the readme; anything else (build/, lib/, tools/, ...) is wrong
        plumbing = {"[Content_Types].xml", "_rels/.rels"}
        extra = [n for n in names if n not in plumbing | {f"{id}.nuspec", "README.md"}
                 and not re.fullmatch(r"package/services/metadata/core-properties/[0-9a-f]{32}\.psmdcp", n)]
        if extra:
            bad.append(f"{id}: unexpected entries {extra}")
        if "README.md" not in names or z.read("README.md") != readme:
            bad.append(f"{id}: README.md is missing or differs from the source")
        nuspec = z.read(f"{id}.nuspec").decode()
    def field(tag):
        m = re.search(rf"<{tag}(?: [^>]*)?>([^<]*)</{tag}>", nuspec)
        return m.group(1) if m else None
    want = {"id": id, "version": version, "authors": "Frostdev", "license": "MIT", "readme": "README.md",
            "description": reserved[0].replace("&", "&amp;")}
    for tag, value in want.items():
        if field(tag) != value:
            bad.append(f"{id}: nuspec <{tag}> is {field(tag)!r}, want {value!r}")
    if not re.search(r'<license type="expression">MIT</license>', nuspec):
        bad.append(f"{id}: nuspec license is not the MIT expression")
    if "<dependencies" in nuspec or "<frameworkAssemblies" in nuspec or "<references" in nuspec:
        bad.append(f"{id}: nuspec lists dependencies or references")
    print(f"pack: ok {id} {version} {len(names)} files sha256={hashlib.sha256(open(path, 'rb').read()).hexdigest()}")
if bad:
    sys.exit("pack: " + "\npack: ".join(bad))
PY
cp "$work"/nupkg/*.nupkg "$out/"
echo "pack: wrote ${#ids[@]} packages to $out (never uploaded: see UPLOAD.md)"
