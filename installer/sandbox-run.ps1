# SPDX-License-Identifier: GPL-3.0-or-later
# Runs inside Windows Sandbox, started by sandbox-test.ps1. Windows PowerShell 5.1: keep the BOM.
# Do not run it elsewhere: it installs, changes the registry and presses keys.
if ($env:USERNAME -ne 'WDAGUtilityAccount') { throw 'Only for Windows Sandbox.' }
$out = 'C:\out'
function Write-Log($text) { Add-Content "$out\log.txt" $text -Encoding UTF8 }
function Test-That($what, $ok, $detail = '') { Write-Log ("{0} {1} {2}" -f $(if ($ok) { 'ok  ' } else { 'FAIL' }), $what, $detail) }

Add-Type -AssemblyName System.Windows.Forms, System.Drawing
Add-Type -Namespace Native -Name Window -MemberDefinition @"
[DllImport("user32.dll")] public static extern System.IntPtr GetForegroundWindow();
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(System.IntPtr h);
[DllImport("user32.dll")] public static extern void mouse_event(uint flags, int x, int y, uint data, System.UIntPtr extra);
[DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(System.IntPtr h, out uint p);
"@
function Get-Front {
    $id = [uint32]0; [void][Native.Window]::GetWindowThreadProcessId([Native.Window]::GetForegroundWindow(), [ref]$id)
    $process = Get-Process -Id $id -ErrorAction SilentlyContinue
    "$($process.ProcessName)|$($process.MainWindowTitle)"
}
function Save-Screen($name) {
    $bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $image = New-Object Drawing.Bitmap $bounds.Width, $bounds.Height
    $graphics = [Drawing.Graphics]::FromImage($image); $graphics.CopyFromScreen(0, 0, 0, 0, $image.Size)
    $image.Save("$out\$name.png"); $graphics.Dispose(); $image.Dispose()
}
function Send-Keys($keys, $wait) { [Windows.Forms.SendKeys]::SendWait($keys); Start-Sleep -Milliseconds $wait }

# Opens a folder in Explorer with the named items selected (all without names) and in front.
function Select-Items($folder, $names) {
    $shell = New-Object -ComObject Shell.Application
    Start-Process explorer.exe $folder
    $script:view = $null
    for ($i = 0; $i -lt 60 -and -not $script:view; $i++) {
        Start-Sleep -Milliseconds 250
        foreach ($window in $shell.Windows()) { if ($window.Document.Folder.Self.Path -eq $folder) { $script:view = $window } }
    }
    Start-Sleep -Milliseconds 800
    $flags = 1 + 4 + 8 + 16
    foreach ($item in @($view.Document.Folder.Items())) {
        if (-not $names -or $names -contains (Split-Path $item.Path -Leaf)) { $view.Document.SelectItem($item, $flags); $flags = 1 }
    }
    # Refused unless the last input came from here: a mouse move by nothing.
    for ($i = 0; $i -lt 20 -and [Native.Window]::GetForegroundWindow() -ne [IntPtr]$view.HWND; $i++) {
        [Native.Window]::mouse_event(1, 0, 0, 0, [UIntPtr]::Zero); Start-Sleep -Milliseconds 50
        [void][Native.Window]::SetForegroundWindow([IntPtr]$view.HWND)
    }
    Start-Sleep -Milliseconds 500
}
function Invoke-Menu($key, $shot, $wait = 3500) { Send-Keys '+{F10}' 1000; if ($shot) { Save-Screen $shot }; Send-Keys $key $wait }
function Close-All { Get-Process seedarc_gui -ErrorAction SilentlyContinue | Stop-Process; foreach ($w in @((New-Object -ComObject Shell.Application).Windows())) { try { $w.Quit() } catch {} }; Start-Sleep -Milliseconds 500 }

function Get-Registry {
    # The places the installer writes to, and any other mention of it. Not all classes: a new
    # Windows still registers its own apps there in the background.
    foreach ($hive in 'HKCU', 'HKLM') {
        foreach ($key in '*', 'Directory', 'SystemFileAssociations', '.sarc') { reg.exe query "$hive\Software\Classes\$key" /s 2>$null }
        reg.exe query "$hive\Software\Classes" /f SeedArc /s 2>$null | Where-Object { $_ -match '^HKEY' }
    }
    reg.exe query HKCU\Software\Classes\CLSID 2>$null
    (Get-Item HKCU:\Environment).GetValue('Path', '', 'DoNotExpandEnvironmentNames')
    (Get-Item 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment').GetValue('Path', '', 'DoNotExpandEnvironmentNames')
}
function Compare-Registry($what, $before) {
    $changes = @(Compare-Object @($before) @(Get-Registry) | Where-Object { $_.InputObject -and $_.InputObject -notmatch '\\Local Settings' })
    Test-That $what ($changes.Count -eq 0) (($changes | Select-Object -First 8 | ForEach-Object { "$($_.SideIndicator)$($_.InputObject)" }) -join ' ; ')
}
# How much of the screen has about this colour, in samples of every fourth pixel each way.
function Measure-Color($r, $g, $b) {
    $bounds = [Windows.Forms.Screen]::PrimaryScreen.Bounds
    $image = New-Object Drawing.Bitmap $bounds.Width, $bounds.Height
    $graphics = [Drawing.Graphics]::FromImage($image); $graphics.CopyFromScreen(0, 0, 0, 0, $image.Size)
    $count = 0
    for ($y = 0; $y -lt $image.Height; $y += 4) { for ($x = 0; $x -lt $image.Width; $x += 4) {
        $c = $image.GetPixel($x, $y)
        if ([Math]::Abs($c.R - $r) -lt 12 -and [Math]::Abs($c.G - $g) -lt 12 -and [Math]::Abs($c.B - $b) -lt 12) { $count++ }
    } }
    $graphics.Dispose(); $image.Dispose(); $count
}
function Install($scope, $tasks) { (Start-Process C:\in\setup.exe "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART $scope /TASKS=`"$tasks`"" -Wait -PassThru).ExitCode }
function Uninstall($app) {
    $code = (Start-Process "$app\unins000.exe" '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART' -Wait -PassThru).ExitCode
    for ($i = 0; $i -lt 40 -and (Test-Path $app); $i++) { Start-Sleep -Milliseconds 250 }
    Test-That "uninstall $app" ($code -eq 0 -and -not (Test-Path $app)) "code=$code"
}
function New-Data($folder) {
    mkdir "$folder\资料 夹" -Force | Out-Null
    1..3 | ForEach-Object { "text $_" | Set-Content "$folder\f$_.txt" }; 'in' | Set-Content "$folder\资料 夹\in.txt"
}

try {
    Write-Log "Windows $([Environment]::OSVersion.Version), VC runtime present: $(Test-Path $env:SystemRoot\System32\msvcp140.dll)"
    Set-ItemProperty HKCU:\Environment Path '%USERPROFILE%\tools;C:\other' -Type ExpandString
    # Explorer writes to the user's classes when it first runs.
    New-Data 'C:\t\warm'; Select-Items 'C:\t\warm' 'f1.txt'; Send-Keys '+{F10}' 1000; Send-Keys '{ESC}' 300; Close-All
    $clean = Get-Registry

    # ---- For this user, everything selected.
    $app = "$env:LOCALAPPDATA\Programs\SeedArc"
    $code = Install '/CURRENTUSER' 'menu,assoc,desktop,path'
    Test-That 'install for this user' ($code -eq 0 -and (Test-Path "$app\seedarc_gui.exe")) "code=$code"
    $path = (Get-Item HKCU:\Environment).GetValue('Path', '', 'DoNotExpandEnvironmentNames')
    Test-That 'PATH extended' ($path -eq "%USERPROFILE%\tools;C:\other;$app") $path
    $version = & "$app\seedarc.exe" --version 2>&1
    Test-That 'the CLI runs' ($LASTEXITCODE -eq 0) "$version"

    New-Data 'C:\t\one'
    Select-Items 'C:\t\one'; Invoke-Menu 'q' 'menu-compress'
    Test-That 'compress several items' (Test-Path 'C:\t\one\one.sarc'); Close-All
    Select-Items 'C:\t\one' '资料 夹'; Invoke-Menu 'q' 'menu-folder'
    Test-That 'compress a folder' (Test-Path 'C:\t\one\资料 夹.sarc'); Close-All
    Select-Items 'C:\t\one' 'f1.txt'; Invoke-Menu 'k' '' 3000
    $front = Get-Front; Save-Screen 'compress-dialog'; Test-That 'compress dialog in front' ($front -like 'seedarc_gui|*') $front; Close-All

    # Started by a service, as COM starts the menu's server, the window has no right to the front.
    foreach ($action in 'compress-dialog', 'extract-dialog') {
        $list = "$env:TEMP\SeedArc\{$([guid]::NewGuid().ToString().ToUpper())}.txt"
        [IO.File]::WriteAllText($list, "C:\t\one\one.sarc`n")
        Select-Items 'C:\t\one' 'f1.txt'
        [void](Invoke-WmiMethod Win32_Process Create "`"$app\seedarc_gui.exe`" --shell $action --list `"$list`""); Start-Sleep 3
        $front = Get-Front; Test-That "$action comes to the front by itself" ($front -like 'seedarc_gui|*') $front; Close-All
    }

    mkdir C:\t\two | Out-Null; Copy-Item C:\t\one\one.sarc, C:\in\tree.zip C:\t\two
    Select-Items 'C:\t\two'; Invoke-Menu 'y' 'menu-extract' 4000
    Test-That 'extract a .sarc and a .zip together' ((Test-Path 'C:\t\two\one\资料 夹\in.txt') -and (Test-Path 'C:\t\two\tree\a.txt')); Close-All
    # An archive in an archive comes out as the file it is.
    mkdir C:\t\nested\in | Out-Null; Copy-Item C:\in\tree.zip C:\t\nested\in; 'note' | Set-Content C:\t\nested\in\note.txt
    Compress-Archive C:\t\nested\in\* C:\t\nested\outer.zip; Remove-Item C:\t\nested\in -Recurse
    Select-Items 'C:\t\nested' 'outer.zip'; Invoke-Menu 'y' '' 4000
    $inner = 'C:\t\nested\outer\tree.zip'
    Test-That 'extract a .zip that holds a .zip' ((Test-Path 'C:\t\nested\outer\note.txt') -and (Test-Path $inner) -and (Get-FileHash $inner).Hash -eq (Get-FileHash C:\in\tree.zip).Hash); Close-All
    Select-Items 'C:\t\two' 'tree.zip'; Invoke-Menu 'j' 'menu-zip' 3000
    $front = Get-Front; Save-Screen 'extract-dialog'; Test-That 'extract dialog in front' ($front -like 'seedarc_gui|*') $front; Close-All
    Select-Items 'C:\t\two' 'one.sarc'; Send-Keys '{ENTER}' 3500
    $front = Get-Front; Save-Screen 'open-sarc'; Test-That 'a double click opens .sarc' ($front -like 'seedarc_gui|*') $front; Close-All
    # The preview of formats that need a plugin of Qt: the picture is the only thing in its colour.
    mkdir C:\t\pic | Out-Null
    $image = New-Object Drawing.Bitmap 400, 300; $graphics = [Drawing.Graphics]::FromImage($image)
    $graphics.Clear([Drawing.Color]::FromArgb(255, 0, 255)); $image.Save('C:\t\pic\a.jpg', [Drawing.Imaging.ImageFormat]::Jpeg)
    $graphics.Clear([Drawing.Color]::FromArgb(0, 255, 0)); $image.Save('C:\t\pic\b.gif', [Drawing.Imaging.ImageFormat]::Gif)
    $graphics.Dispose(); $image.Dispose()
    Select-Items 'C:\t\pic'; Invoke-Menu 'q' ''; Close-All
    Select-Items 'C:\t\pic' 'pic.sarc'; Send-Keys '{ENTER}' 3500
    # The first row has the focus but is not selected yet: down first, then back up.
    Send-Keys '{DOWN}' 2000; Save-Screen 'preview-gif'; $count = Measure-Color 0 255 0; Test-That 'a GIF is previewed' ($count -gt 500) "samples=$count"
    Send-Keys '{UP}' 2000; Save-Screen 'preview-jpeg'; $count = Measure-Color 255 0 255; Test-That 'a JPEG is previewed' ($count -gt 500) "samples=$count"
    Close-All
    # Enter on several items: types mixed, and all of one type.
    mkdir C:\t\enter | Out-Null
    foreach ($name in 'a.txt', 'b.unknown', 'c', 'd.7z', 'e.7z') { 'x' | Set-Content "C:\t\enter\$name" }
    Copy-Item C:\t\two\one.sarc, C:\in\tree.zip C:\t\enter
    foreach ($names in ('one.sarc', 'tree.zip'), ('tree.zip', 'd.7z'), ('d.7z', 'e.7z'), ('a.txt', 'b.unknown'), ('b.unknown', 'c'), ('a.txt', 'one.sarc')) {
        Select-Items 'C:\t\enter' $names; Send-Keys '{ENTER}' 2500
        $count = @(Get-ChildItem C:\t\enter).Count; $gui = @(Get-CimInstance Win32_Process -Filter "Name='seedarc_gui.exe'" | Where-Object CommandLine -match '--shell').Count
        Test-That "Enter on $($names -join ' + ') runs no command" ($count -eq 7 -and $gui -eq 0) "items=$count gui=$gui $(Get-Front)"
        Get-Process OpenWith, notepad -ErrorAction SilentlyContinue | Stop-Process -Force; Close-All
        Get-ChildItem C:\t\enter | Where-Object { $_.PSIsContainer -or $_.Name -like 'enter*' } | Remove-Item -Recurse
    }
    Select-Items 'C:\t\two' 'tree.zip'; Send-Keys '{ENTER}' 2500
    $front = Get-Front; Test-That 'a double click on .zip is left alone' ($front -like 'explorer|*') $front; Close-All

    # ---- Again without any task: the items and the association go away.
    $code = Install '/CURRENTUSER' ''
    $left = @(reg.exe query HKCU\Software\Classes /f SeedArc /s 2>$null | Where-Object { $_ -match '^HKEY' -and $_ -notmatch '\\Local Settings' })
    $owner = (Get-ItemProperty HKCU:\Software\Classes\.sarc -ErrorAction SilentlyContinue).'(default)'
    Test-That 'deselected tasks are undone' ($code -eq 0 -and $left.Count -eq 0 -and -not $owner) "left=$($left -join ' ; ') owner=$owner"
    $path = (Get-Item HKCU:\Environment).GetValue('Path', '', 'DoNotExpandEnvironmentNames')
    Test-That 'PATH restored' ($path -eq '%USERPROFILE%\tools;C:\other') $path
    $code = Install '/CURRENTUSER' 'menu,assoc,path'
    Uninstall $app
    Compare-Registry 'registry as before the installation' $clean

    # ---- What the user had before stays: a PATH entry, a shortcut, another program's files.
    function Get-UserPath { (Get-Item HKCU:\Environment).GetValue('Path', '', 'DoNotExpandEnvironmentNames') }
    $link = "$([Environment]::GetFolderPath('Desktop'))\SeedArc.lnk"
    $theirs = "C:\before;$app;C:\after"
    foreach ($tasks in '', 'path') {
        Set-ItemProperty HKCU:\Environment Path $theirs -Type ExpandString
        [void](Install '/CURRENTUSER' $tasks); $installed = Get-UserPath
        [void](Install '/CURRENTUSER' ''); $again = Get-UserPath
        Uninstall $app
        Test-That "the user's PATH entry stays (tasks: $tasks)" ($installed -eq $theirs -and $again -eq $theirs -and (Get-UserPath) -eq $theirs) "$installed | $again | $(Get-UserPath)"
    }
    Set-ItemProperty HKCU:\Environment Path '%USERPROFILE%\tools;C:\other' -Type ExpandString

    [void](Install '/CURRENTUSER' 'desktop'); $made = Test-Path $link
    [void](Install '/CURRENTUSER' '')
    Test-That 'the desktop shortcut goes with its task' ($made -and -not (Test-Path $link)) "made=$made"
    [void](Install '/CURRENTUSER' 'desktop')
    $shell = New-Object -ComObject WScript.Shell
    $shortcut = $shell.CreateShortcut($link); $shortcut.TargetPath = "$env:SystemRoot\notepad.exe"; $shortcut.Save()
    [void](Install '/CURRENTUSER' '')
    Test-That 'a shortcut to something else stays' (Test-Path $link)
    Remove-Item $link -ErrorAction SilentlyContinue
    Uninstall $app

    mkdir C:\t\theirs | Out-Null; 'theirs' | Set-Content C:\t\theirs\msvcp140.dll
    $code = Install '/CURRENTUSER /DIR=C:\t\theirs' ''
    Test-That "another program's folder is refused" ($code -ne 0 -and @(Get-ChildItem C:\t\theirs).Count -eq 1 -and (Get-Content C:\t\theirs\msvcp140.dll) -eq 'theirs') "code=$code"
    mkdir C:\t\notes | Out-Null; 'mine' | Set-Content C:\t\notes\note.txt
    $code = Install '/CURRENTUSER /DIR=C:\t\notes' ''
    Test-That 'a folder with other files is accepted' ($code -eq 0 -and (Test-Path C:\t\notes\seedarc_gui.exe)) "code=$code"
    [void](Start-Process C:\t\notes\unins000.exe '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART' -Wait -PassThru); Start-Sleep 2
    Test-That 'and keeps them' ((Get-Content C:\t\notes\note.txt) -eq 'mine' -and -not (Test-Path C:\t\notes\seedarc_gui.exe))
    # The key itself stays: the program's own settings are below it.
    Test-That "the installer's note on PATH is gone" ($null -eq (Get-ItemProperty HKCU:\Software\SeedArc -ErrorAction SilentlyContinue).PathEntry)

    # ---- Over an older version, with its window open: the tasks chosen then stay.
    if (Test-Path C:\in\previous.exe) {
        $silent = '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER'
        $uninstallKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\*'
        [void](Install '/CURRENTUSER' 'menu,assoc,path')
        $files = @(Get-ChildItem $app -Recurse -File -Exclude 'unins*' | Get-FileHash | ForEach-Object { "$($_.Hash) $($_.Path)" })
        Uninstall $app
        $code = (Start-Process C:\in\previous.exe "$silent /TASKS=`"menu,assoc,path`"" -Wait -PassThru).ExitCode
        $old = "$(& "$app\seedarc.exe" --version)"
        Start-Process "$app\seedarc_gui.exe"; Start-Sleep 3
        $open = @(Get-Process seedarc_gui -ErrorAction SilentlyContinue).Count
        Test-That 'install the older version and open it' ($code -eq 0 -and $open -eq 1) "code=$code open=$open $old"
        $code = (Start-Process C:\in\setup.exe $silent -Wait -PassThru).ExitCode
        $new = "$(& "$app\seedarc.exe" --version)"
        Test-That 'upgrade' ($code -eq 0 -and $new -eq $version -and $new -ne $old) "code=$code $old -> $new"
        $now = @(Get-ChildItem $app -Recurse -File -Exclude 'unins*' | Get-FileHash | ForEach-Object { "$($_.Hash) $($_.Path)" })
        $changes = @(Compare-Object $files $now)
        Test-That 'the files are those of a new installation' ($files.Count -gt 0 -and $changes.Count -eq 0) "files=$($now.Count) $($changes.InputObject -join ' ; ')"
        $listed = @(Get-ItemProperty $uninstallKey | Where-Object DisplayName -like 'SeedArc*')
        Test-That 'listed once among the installed programs' ($listed.Count -eq 1 -and "SeedArc $($listed[0].DisplayVersion)" -eq $new) "$($listed.DisplayName -join ' ; ')"
        $path = (Get-Item HKCU:\Environment).GetValue('Path', '', 'DoNotExpandEnvironmentNames')
        # Versions up to 1.1.2 did not note whose the entry is; with their task it is ours.
        Test-That 'PATH extended once' ($path -eq "%USERPROFILE%\tools;C:\other;$app") $path
        Get-Process seedarc_gui -ErrorAction SilentlyContinue | Stop-Process
        New-Data 'C:\t\upgraded'
        Select-Items 'C:\t\upgraded'; Invoke-Menu 'q' ''
        Test-That 'compress after the upgrade' (Test-Path 'C:\t\upgraded\upgraded.sarc'); Close-All
        Uninstall $app
        Compare-Registry 'registry as before (upgraded)' $clean
    }

    # ---- .sarc belongs to another program.
    New-Item HKCU:\Software\Classes\.sarc -Value 'Other.Program' -Force | Out-Null
    $claimed = Get-Registry
    [void](Install '/CURRENTUSER' 'assoc')
    Test-That "another program's .sarc is kept" ((Get-Item HKCU:\Software\Classes\.sarc).GetValue('') -eq 'Other.Program')
    Uninstall $app
    Compare-Registry "another program's .sarc after uninstalling" $claimed
    Remove-Item HKCU:\Software\Classes\.sarc

    # ---- For all users.
    $app = "$env:ProgramFiles\SeedArc"
    $code = Install '/ALLUSERS' 'menu,assoc,path'
    Test-That 'install for all users' ($code -eq 0 -and (Test-Path "$app\seedarc_gui.exe")) "code=$code"
    New-Data 'C:\t\three'
    Select-Items 'C:\t\three'; Invoke-Menu 'q' ''
    Test-That 'compress (all users)' (Test-Path 'C:\t\three\three.sarc'); Close-All

    Uninstall $app
    Compare-Registry 'registry as before (all users)' $clean

    # ---- An account without administrator rights can install for itself.
    $password = ConvertTo-SecureString ([guid]::NewGuid().ToString() + 'aA1!') -AsPlainText -Force
    New-LocalUser plain -Password $password | Out-Null; Add-LocalGroupMember -SID S-1-5-32-545 -Member plain
    $credential = New-Object Management.Automation.PSCredential 'plain', $password
    $process = Start-Process C:\in\setup.exe '/VERYSILENT /SUPPRESSMSGBOXES /NORESTART /CURRENTUSER' -Credential $credential -WorkingDirectory C:\ -LoadUserProfile -PassThru
    [void]$process.WaitForExit(60000)
    Test-That 'install as a standard user' (Test-Path 'C:\Users\plain\AppData\Local\Programs\SeedArc\seedarc_gui.exe') "exited=$($process.HasExited)"
} catch { Write-Log "ERROR $_ $($_.ScriptStackTrace)" }
Write-Log 'done'