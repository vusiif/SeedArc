# SPDX-License-Identifier: GPL-3.0-or-later
# Installs, uses and uninstalls the installer inside Windows Sandbox and prints the log. Nothing
# is installed or registered on this computer. Screenshots and the log go to -OutputDir.
# With -Previous, the installer of an older version, it also upgrades from that.
# Needs PowerShell 7 and the Windows Sandbox feature; takes about two minutes.
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Installer,
    [string]$Previous,
    [string]$OutputDir = "$PSScriptRoot/../build/installer/sandbox",
    [int]$TimeoutSeconds = 420
)
$ErrorActionPreference = 'Stop'
if (Get-Process WindowsSandbox* -ErrorAction SilentlyContinue) { throw 'A sandbox is already running.' }
$in = "$OutputDir/in"; $out = "$OutputDir/out"
# Before anything is cleared: they may lie in there.
$Installer = (Resolve-Path $Installer).Path
if ($Previous) { $Previous = (Resolve-Path $Previous).Path }
foreach ($directory in $in, $out) {
    $full = [IO.Path]::GetFullPath($directory, $PWD.Path) + [IO.Path]::DirectorySeparatorChar
    if ("$Installer".StartsWith($full, 'OrdinalIgnoreCase') -or "$Previous".StartsWith($full, 'OrdinalIgnoreCase')) {
        throw "$directory is cleared first: move the installer out of it."
    }
}
foreach ($directory in $in, $out) {
    if (Test-Path $directory) { Remove-Item $directory -Recurse -Force }
    New-Item -ItemType Directory -Force $directory | Out-Null
}
Copy-Item $Installer "$in/setup.exe"
if ($Previous) { Copy-Item $Previous "$in/previous.exe" }
Copy-Item "$PSScriptRoot/sandbox-run.ps1" $in
Copy-Item "$PSScriptRoot/../tests/foreign/fixtures/tree.zip" $in
$wsb = "$OutputDir/test.wsb"
@"
<Configuration>
<Networking>Disable</Networking><ClipboardRedirection>Disable</ClipboardRedirection>
<AudioInput>Disable</AudioInput><VideoInput>Disable</VideoInput><PrinterRedirection>Disable</PrinterRedirection>
<MappedFolders>
<MappedFolder><HostFolder>$([Security.SecurityElement]::Escape((Resolve-Path $in).Path))</HostFolder><SandboxFolder>C:\in</SandboxFolder><ReadOnly>true</ReadOnly></MappedFolder>
<MappedFolder><HostFolder>$([Security.SecurityElement]::Escape((Resolve-Path $out).Path))</HostFolder><SandboxFolder>C:\out</SandboxFolder><ReadOnly>false</ReadOnly></MappedFolder>
</MappedFolders>
<LogonCommand><Command>powershell.exe -NoProfile -WindowStyle Hidden -ExecutionPolicy Bypass -File C:\in\sandbox-run.ps1</Command></LogonCommand>
</Configuration>
"@ | Set-Content $wsb
$sandbox = Start-Process -PassThru "$env:SystemRoot/System32/WindowsSandbox.exe" -ArgumentList "`"$((Resolve-Path $wsb).Path)`""
$log = "$out/log.txt"
$clock = [Diagnostics.Stopwatch]::StartNew()
$done = $false
while (-not $done -and -not $sandbox.HasExited -and $clock.Elapsed.TotalSeconds -lt $TimeoutSeconds) {
    Start-Sleep 2
    # Unreadable for the moment while the sandbox writes to it: looked at again next time.
    $done = (Test-Path $log) -and (Select-String -Quiet '^done' $log -ErrorAction SilentlyContinue)
}
# Only the one started here: another may have been opened meanwhile.
$ended = $sandbox.HasExited
if (-not $ended) {
    Get-CimInstance Win32_Process -Filter "Name='WindowsSandboxClient.exe' and ParentProcessId=$($sandbox.Id)" |
        ForEach-Object { Stop-Process -Id $_.ProcessId -ErrorAction SilentlyContinue }
    Stop-Process -Id $sandbox.Id -ErrorAction SilentlyContinue
}
if (Test-Path $log) { Get-Content $log -Encoding utf8 }
if (-not $done -and $ended) { throw 'The sandbox did not start, or was closed before the end.' }
if (-not $done) { throw "Stopped by the limit of $TimeoutSeconds s." }
if (Select-String -Quiet '^(FAIL|ERROR)' $log) { exit 1 }