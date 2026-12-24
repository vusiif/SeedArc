# SPDX-License-Identifier: GPL-3.0-or-later
# Packs, verifies and lists the size of trees with every --block setting, with seedarc.exe itself.
#   pwsh block_product.ps1 -Exe seedarc.exe -Work <empty directory> -Out raw.jsonl name=tree ...
# One JSON line per tree, tier and setting; CPU seconds are of the whole process, at idle priority.
[CmdletBinding(PositionalBinding = $false)]
param([string]$Exe, [string]$Work, [string]$Out, [int]$Jobs = 2,
      [Parameter(ValueFromRemainingArguments)][string[]]$Trees)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).Path
function Measure-Run([string[]]$Arguments) {
    $info = [Diagnostics.ProcessStartInfo]::new($Exe)
    foreach ($a in $Arguments) { $info.ArgumentList.Add($a) }
    $info.RedirectStandardOutput = $true
    $clock = [Diagnostics.Stopwatch]::StartNew()
    $p = [Diagnostics.Process]::Start($info)
    $p.PriorityClass = 'Idle'
    $text = $p.StandardOutput.ReadToEnd()
    $p.WaitForExit()
    if ($p.ExitCode -ne 0) { throw "$($Arguments -join ' '): exit $($p.ExitCode)" }
    @{ text = $text; wall = [math]::Round($clock.Elapsed.TotalSeconds, 2)
       cpu = [math]::Round($p.TotalProcessorTime.TotalSeconds, 2) }
}
foreach ($item in $Trees) {
    $name, $tree = $item -split '=', 2
    foreach ($tier in 'fastest', 'medium') {
        foreach ($block in 'none', '4M', '1M', 'file') {
            $archive = Join-Path $Work "$name-$tier-$block.sarc"
            $options = @('compress', $tree, '-o', $archive, '--format', 'sarc2', '--tier', $tier,
                         '--jobs', "$Jobs")
            if ($block -ne 'none') { $options += '--block', $block }
            $pack = Measure-Run $options
            $verify = Measure-Run @('verify', $archive, '--jobs', "$Jobs")
            $d = (& $Exe describe $archive | ConvertFrom-Json)
            [ordered]@{ name = $name; tier = $tier; block = $block; files = $d.files
                frames = $d.frames; raw = $d.expanded_bytes; archive = $d.archive_bytes
                index = $d.trailer_stored_bytes
                tables = [long]([regex]::Match($pack.text, 'front tables: (\d+)').Groups[1].Value + '')
                pack_cpu = $pack.cpu; pack_wall = $pack.wall
                verify_cpu = $verify.cpu; verify_wall = $verify.wall
                sha256 = (Get-FileHash $archive -Algorithm SHA256).Hash } |
                ConvertTo-Json -Compress | Add-Content $Out
            Remove-Item $archive
        }
    }
}
