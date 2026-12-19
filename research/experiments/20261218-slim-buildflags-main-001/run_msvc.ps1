# SPDX-License-Identifier: GPL-3.0-or-later
# SLIM-003: build the msvc-vs2026-gui-release preset four times in separate build trees, changing
# only the Release compile / link flags, and record executable sizes, CTest results and link maps.
# Run from the repository root: pwsh -File research/experiments/20261218-slim-buildflags-main-001/run_msvc.ps1
# Needs SEEDARC_QT_ROOT (Qt 6 msvc2022_64) and VCPKG_ROOT (the preset's toolchain file). Build trees go to build/slim-<config> (ignored by git).
param([string[]]$Configs = @('base', 'gw', 'lto', 'gw-lto'))
$ErrorActionPreference = 'Stop'
$runDir = $PSScriptRoot
$baseC = '/O2 /Ob2 /DNDEBUG'
$link = '/INCREMENTAL:NO /MAP'  # /MAP only writes a .map next to the exe
$results = Join-Path $runDir 'msvc-results.jsonl'

foreach ($cfg in $Configs) {
    $bin = "build/slim-$cfg"
    $flags = $baseC
    if ($cfg -match 'gw') { $flags = "$baseC /Gw" }
    $ipo = if ($cfg -match 'lto') { 'ON' } else { 'OFF' }
    $t0 = Get-Date
    cmake --preset msvc-vs2026-gui-release -B $bin `
        "-DCMAKE_CXX_FLAGS_RELEASE=$flags" "-DCMAKE_C_FLAGS_RELEASE=$flags" `
        "-DCMAKE_EXE_LINKER_FLAGS_RELEASE=$link" "-DCMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE=$ipo" `
        *> (Join-Path $runDir "configure-$cfg.log")
    $configureExit = $LASTEXITCODE
    if ($configureExit -ne 0) { throw "configure failed for $cfg (see configure-$cfg.log)" }
    cmake --build $bin --config Release --parallel *> (Join-Path $runDir "build-$cfg.log")
    $buildExit = $LASTEXITCODE
    $buildSeconds = [int]((Get-Date) - $t0).TotalSeconds
    $warnings = (Select-String -Path (Join-Path $runDir "build-$cfg.log") -Pattern ': warning ' |
        ForEach-Object { $_.Line } | Sort-Object -Unique).Count
    $t1 = Get-Date
    ctest --test-dir $bin -C Release -j 8 --output-on-failure *> (Join-Path $runDir "ctest-$cfg.log")
    $ctestExit = $LASTEXITCODE
    $ctestSeconds = [int]((Get-Date) - $t1).TotalSeconds
    $summary = (Select-String -Path (Join-Path $runDir "ctest-$cfg.log") -Pattern 'tests passed').Line
    $exes = @{}
    foreach ($e in @("$bin/cli/Release/seedarc.exe", "$bin/gui/Release/seedarc_gui.exe")) {
        if (Test-Path $e) {
            $exes[(Split-Path $e -Leaf)] = @{
                bytes  = (Get-Item $e).Length
                sha256 = (Get-FileHash $e -Algorithm SHA256).Hash
            }
        }
    }
    # Does the zstd legacy decoder (v0.1-v0.7 frames) reach the executable?
    $legacy = @{}
    foreach ($m in @("$bin/cli/Release/seedarc.map", "$bin/gui/Release/seedarc_gui.map")) {
        if (Test-Path $m) {
            $legacy[(Split-Path $m -Leaf)] = (Select-String -Path $m -Pattern 'zstd_v0[1-7]' |
                ForEach-Object { if ($_.Line -match '(zstd_v0[1-7])') { $Matches[1] } } |
                Sort-Object -Unique) -join ','
        }
    }
    [ordered]@{
        config = $cfg; cflags = $flags; link = $link; ipo = $ipo
        configure_exit = $configureExit; build_exit = $buildExit; build_seconds = $buildSeconds
        warning_lines = $warnings; ctest_exit = $ctestExit; ctest_seconds = $ctestSeconds
        ctest_summary = $summary; exes = $exes; zstd_legacy_objects_in_map = $legacy
        finished = (Get-Date).ToString('o')
    } | ConvertTo-Json -Compress -Depth 5 | Add-Content -Path $results -Encoding utf8
}
