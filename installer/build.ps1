# SPDX-License-Identifier: GPL-3.0-or-later
# Collects the Release programs, Qt, the C++ runtime and the license texts, and compiles
# seedarc.iss. Needs PowerShell 7, Inno Setup 7, and a finished build of the
# msvc-vs2026-gui-release preset. Installs nothing.
[CmdletBinding()]
param(
    [string]$BuildDir = "$PSScriptRoot/../build/msvc-vs2026-gui-release",
    [string]$OutputDir = "$PSScriptRoot/../build/installer",
    [string]$QtRoot = $env:SEEDARC_QT_ROOT,
    [string]$Iscc = "$env:ProgramFiles/Inno Setup 7/ISCC.exe",
    [switch]$Overwrite # an installer of this version that is there already
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/..").Path
if (-not $QtRoot) { throw 'Set SEEDARC_QT_ROOT or pass -QtRoot.' }

$version = [regex]::Match((Get-Content "$root/CMakeLists.txt" -Raw), 'project\(SeedArc VERSION ([0-9.]+)').Groups[1].Value
$clsids = [regex]::Matches((Get-Content "$root/shell/shell_verbs.hpp" -Raw), '// \{([0-9A-F-]{36})\}\s+ShellVerb\{[^"]+L"([a-z-]+)"')
$byAction = @{}
foreach ($match in $clsids) { $byAction[$match.Groups[2].Value] = $match.Groups[1].Value }
if (-not $version -or $byAction.Count -ne 4) { throw 'Cannot read the version or the CLSIDs.' }

# It may be the published one, which cannot be made again byte for byte.
if ((Test-Path "$OutputDir/SeedArc-$version-x64-setup.exe") -and -not $Overwrite) {
    throw "SeedArc-$version-x64-setup.exe is there already. Pass another -OutputDir, or -Overwrite."
}
$built = "$(& "$BuildDir/cli/Release/seedarc.exe" --version)"
if ($built -ne "SeedArc $version") { throw "The build is '$built', not SeedArc ${version}: build it again." }

# The runtime of the newest toolset, whatever edition of Visual Studio it belongs to.
$vswhere = "${env:ProgramFiles(x86)}/Microsoft Visual Studio/Installer/vswhere.exe"
$crt = & $vswhere -products * -prerelease -find 'VC\Redist\MSVC\*\x64\Microsoft.VC*.CRT' |
    Sort-Object { [version](Split-Path (Split-Path (Split-Path $_)) -Leaf) } | Select-Object -Last 1
if (-not $crt) { throw 'The Visual C++ redistributable files were not found.' }

$stage = "$OutputDir/stage"
if ((Test-Path "$stage/*") -and -not (Test-Path "$stage/seedarc_gui.exe")) { throw "$stage is not from this script." }
if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
New-Item -ItemType Directory -Force "$stage/platforms", "$stage/imageformats", "$stage/licenses" | Out-Null

Copy-Item "$BuildDir/gui/Release/seedarc_gui.exe", "$BuildDir/shell/Release/seedarc_shell.exe",
    "$BuildDir/cli/Release/seedarc.exe" $stage
Copy-Item "$QtRoot/bin/Qt6Core.dll", "$QtRoot/bin/Qt6Gui.dll", "$QtRoot/bin/Qt6Widgets.dll" $stage
Copy-Item "$QtRoot/plugins/platforms/qwindows.dll" "$stage/platforms"
# For the preview; Qt itself reads PNG and BMP only.
foreach ($format in 'qjpeg', 'qgif', 'qico') {
    Copy-Item "$QtRoot/plugins/imageformats/$format.dll" "$stage/imageformats"
}
foreach ($dll in 'msvcp140', 'msvcp140_1', 'msvcp140_2', 'msvcp140_atomic_wait', 'vcruntime140', 'vcruntime140_1') {
    Copy-Item "$crt/$dll.dll" $stage
}

$ports = "$BuildDir/vcpkg_installed/x64-windows-static-md/share"
$sbom = @(Get-ChildItem "$QtRoot/sbom/qtbase-*.spdx" | Where-Object Name -NotLike '*.source.spdx')
if ($sbom.Count -ne 1 -or $sbom[0].Name -ne 'qtbase-6.12.0.spdx') {
    throw 'Qt is not 6.12.0: update licenses/THIRD-PARTY.txt and this check.'
}
$licenses = [ordered]@{
    'THIRD-PARTY.txt'          = "$PSScriptRoot/licenses/THIRD-PARTY.txt"
    'SeedArc-GPL-3.0.txt'      = "$root/LICENSE"
    'LGPL-3.0.txt'             = "$PSScriptRoot/licenses/LGPL-3.0.txt"
    'Qt-qtbase-6.12.0.spdx'    = $sbom[0].FullName
    '7-Zip-License.txt'        = "$root/third_party/7zip/DOC/License.txt"
    '7-Zip-LGPL-2.1.txt'       = "$root/third_party/7zip/DOC/copying.txt"
    'LZMA-SDK.txt'             = "$root/third_party/7zip/DOC/lzma-sdk.txt"
    'unrarun-LICENSE.txt'      = "$root/third_party/unrarun/LICENSE"
    'unrarun-NOTICE.txt'       = "$root/third_party/unrarun/NOTICE"
    'KindProbe-LICENSE.txt'    = "$root/third_party/kindprobe/LICENSE"
    'KindProbe-PROVENANCE.md'  = "$root/third_party/kindprobe/seedarc/PROVENANCE.md"
    'Apache-2.0.txt'           = "$PSScriptRoot/licenses/Apache-2.0.txt"
    'Unicode-3.0.txt'          = "$root/third_party/unicode-ucd/17.0.0/license.txt"
    'zstd.txt'                 = "$ports/zstd/copyright"
    'liblzma.txt'              = "$ports/liblzma/copyright"
}
foreach ($entry in $licenses.GetEnumerator()) { Copy-Item $entry.Value "$stage/licenses/$($entry.Key)" }

# The wizard's notice page: lines starting with "# " are headings.
$rtf = foreach ($line in Get-Content "$PSScriptRoot/notice.txt" -Encoding utf8) {
    $heading = $line.StartsWith('# ')
    $text = -join ($line.Substring($heading ? 2 : 0).ToCharArray() | ForEach-Object {
            $_ -in '\', '{', '}' ? "\$_" : [int]$_ -lt 128 ? "$_" : "\u$([int16]([int]$_ -gt 32767 ? [int]$_ - 65536 : [int]$_))?"
        })
    $heading ? "{\b\fs21 $text}\par" : "$text\par"
}
Set-Content "$OutputDir/notice.rtf" -Encoding ascii (
    "{\rtf1\ansi\uc1\deff0{\fonttbl{\f0\fnil\fcharset134 Microsoft YaHei UI;}}\f0\fs18\sl300\slmult1`n" + ($rtf -join "`n") + "`n}")

$stage = (Resolve-Path $stage).Path
& $Iscc /Qp "/O$((Resolve-Path $OutputDir).Path)" "/DStageDir=$stage" "/DAppVersion=$version" `
    "/DClsidCompressQuick=$($byAction['compress-quick'])" "/DClsidCompressDialog=$($byAction['compress-dialog'])" `
    "/DClsidExtractQuick=$($byAction['extract-quick'])" "/DClsidExtractDialog=$($byAction['extract-dialog'])" `
    "$PSScriptRoot/seedarc.iss"
if ($LASTEXITCODE -ne 0) { throw "ISCC failed with $LASTEXITCODE" }
Get-Item "$OutputDir/SeedArc-$version-x64-setup.exe" | Select-Object FullName, Length
