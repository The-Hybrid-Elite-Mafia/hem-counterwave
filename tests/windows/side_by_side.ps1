# © 2026 Steven Reliford / Hybrid Elite Mafia (HEM). All rights reserved.
# Windows test: a new version installs next to an old one and never touches it, and both program windows really open.
#   old installed -> its window opens -> new installed -> both windows open -> new removed -> old still all there and opens.
# Any failed step ends the script with an error. Pictures of every window go to -Shots.
#   -OpenGl: a software OpenGL (Mesa) opengl32.dll for machines without a graphics card, as GitHub's are. It lies next to
#   the program only while the window is open, and is no part of the installer.
param([Parameter(Mandatory)][string]$OldSetup, [Parameter(Mandatory)][string]$NewSetup, [Parameter(Mandatory)][string]$NewVersion,
      [Parameter(Mandatory)][string]$Song, [Parameter(Mandatory)][string]$Shots, [string]$OpenGl = "", [string]$Tag = "",
      [string]$OldVersion = "") # empty: 1.3.1, which has no version in its folder and shortcut names; every later one has
$ErrorActionPreference = "Stop"
$ProgressPreference = "SilentlyContinue"
$programs = Join-Path $env:LOCALAPPDATA "Programs"
$oldDir = Join-Path $programs $(if ($OldVersion) { "HEM CounterWave $OldVersion" } else { "HEM CounterWave" })
$newDir = Join-Path $programs "HEM CounterWave $NewVersion"
$menu = [Environment]::GetFolderPath("Programs")
$desktop = [Environment]::GetFolderPath("Desktop")
$oldLinks = if ($OldVersion) { "$menu\HEM CounterWave $OldVersion\HEM CounterWave Studio $OldVersion.lnk", "$desktop\HEM CounterWave Studio $OldVersion.lnk" }
            else { "$menu\HEM CounterWave\HEM CounterWave Studio.lnk", "$desktop\HEM CounterWave Studio.lnk" }
$oldTitle = if ($OldVersion) { "HEM CounterWave Studio $OldVersion*" } else { "HEM CounterWave Studio*Hybrid Elite Mafia" }
$newLinks = "$menu\HEM CounterWave $NewVersion\HEM CounterWave Studio $NewVersion.lnk", "$desktop\HEM CounterWave Studio $NewVersion.lnk"
$exeName = "HEM_CounterWave_Studio.exe"
$classes = "HKCU:\Software\Classes"
$removeList = "HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall"
New-Item -ItemType Directory -Force $Shots | Out-Null
$Shots = (Resolve-Path $Shots).Path
$Song = (Resolve-Path $Song).Path

function Need([bool]$ok, [string]$what) {
    if (-not $ok) { Write-Host "FAILED: $what"; throw "side by side: $what" }
    Write-Host "  ok: $what"
}
function Quietly([string]$file, [string[]]$more = @()) {
    $p = Start-Process -PassThru -Wait -FilePath $file -ArgumentList (@("/VERYSILENT", "/SUPPRESSMSGBOXES", "/NORESTART") + $more)
    Need ($p.ExitCode -eq 0) "$(Split-Path $file -Leaf) finished (exit code $($p.ExitCode))"
}
function Prints([string]$dir) { # every file of an installed copy with its checksum
    (Get-ChildItem -Recurse -File $dir | Sort-Object FullName | ForEach-Object { "$($_.FullName) $((Get-FileHash $_.FullName).Hash)" }) -join "`n"
}
function Target([string]$link) { (New-Object -ComObject WScript.Shell).CreateShortcut($link).TargetPath }
function InPlace([string]$dir, [string[]]$links, [string]$who) {
    Need (Test-Path "$dir\$exeName") "$who program is in $dir"
    foreach ($l in $links) { Need ((Test-Path $l) -and ((Target $l) -eq "$dir\$exeName")) "$who shortcut opens $who program: $l" }
}
function OldOpenWith { # the old copy's own entry still starts the old copy
    $key = if ($OldVersion) { "$classes\HEM.CounterWave.$OldVersion" } else { "$classes\Applications\$exeName" }
    $cmd = (Get-ItemProperty "$key\shell\open\command")."(default)"
    Need ($cmd -like "*$oldDir\$exeName*") "old Open-with entry starts the old copy"
}
function Picture([string]$file) { # the whole Windows desktop, as a person would see it
    Add-Type -AssemblyName System.Windows.Forms, System.Drawing
    $b = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap $b.Width, $b.Height
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($b.Location, [System.Drawing.Point]::Empty, $b.Size)
    $bmp.Save($file); $g.Dispose(); $bmp.Dispose()
}
function Colours([string]$ppm) { # number of different colours in the program's own picture of its window
    $raw = [IO.File]::ReadAllBytes($ppm)
    $head = [Text.Encoding]::ASCII.GetString($raw, 0, 32)
    if ($head -notmatch "^P6\s+(\d+)\s+(\d+)\s+255\s") { return 0 }
    $w = [int]$Matches[1]; $h = [int]$Matches[2]; $at = $Matches[0].Length
    if ($raw.Length -ne $at + 3 * $w * $h -or $w -lt 1000) { return 0 }
    $seen = New-Object "System.Collections.Generic.HashSet[int]"
    for ($i = $at; $i + 2 -lt $raw.Length; $i += 21) { [void]$seen.Add(65536 * $raw[$i] + 256 * $raw[$i + 1] + $raw[$i + 2]) }
    return $seen.Count
}
function Opens([string]$dir, [string]$link, [string]$title, [string]$name) {
    if ($OpenGl) { Copy-Item $OpenGl "$dir\opengl32.dll" }
    try {
        # 1. The way a person does it: from the shortcut, with nothing else said. The window must come up, stay up and close.
        Start-Process -FilePath $link
        $p = $null
        for ($i = 0; $i -lt 240 -and -not ($p -and $p.MainWindowTitle); ++$i) {
            Start-Sleep -Milliseconds 250
            $p = Get-Process -Name "HEM_CounterWave_Studio" -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq "$dir\$exeName" } | Select-Object -First 1
        }
        Need ($null -ne $p -and "$($p.MainWindowTitle)" -ne "") "$name window came up from its shortcut"
        Need ($p.MainWindowTitle -like $title) "$name window is called '$($p.MainWindowTitle)'"
        Start-Sleep -Seconds 4
        try { Picture "$Shots\$Tag${name}_desktop.png" } catch { Write-Host "  (no picture of the desktop: $_)" }
        $p.Refresh()
        Need (-not $p.HasExited) "$name window is still up after 4 seconds"
        [void]$p.CloseMainWindow()
        Need ($p.WaitForExit(30000)) "$name window closes"
        # 2. With a song: opened, cleaned, played, and the program's own picture of the finished window.
        $ppm = "$Shots\$Tag${name}_song.ppm"
        $q = Start-Process -PassThru -WorkingDirectory $dir -FilePath "$dir\$exeName" -ArgumentList "--open `"$Song`" --null-audio --wait-renders --select 2 --play --frames 10 --size 1600 940 --screenshot `"$ppm`""
        $null = $q.Handle # keeps the exit code readable
        if (-not $q.WaitForExit(180000)) { $q.Kill(); Need $false "$name with a song finished in 3 minutes" }
        Need ($q.ExitCode -eq 0) "$name with a song ended well (exit code $($q.ExitCode))"
        $n = if (Test-Path $ppm) { Colours $ppm } else { 0 }
        Need ($n -gt 200) "$name drew its window: $n different colours in the picture"
    } finally {
        Get-Process -Name "HEM_CounterWave_Studio" -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq "$dir\$exeName" } | Stop-Process -Force
        if ($OpenGl) { Start-Sleep -Milliseconds 500; Remove-Item "$dir\opengl32.dll" -ErrorAction Continue }
    }
}

Write-Host "1. The old version alone"
Need (-not (Test-Path $oldDir) -and -not (Test-Path $newDir)) "the machine starts with neither version"
Quietly $OldSetup @("/CURRENTUSER", "/TASKS=openwith,desktopicon")
InPlace $oldDir $oldLinks "old"
OldOpenWith
Opens $oldDir $oldLinks[1] $oldTitle "1_old_before"
$before = Prints $oldDir

Write-Host "2. $NewVersion goes in next to it"
Quietly $NewSetup @("/CURRENTUSER", "/TASKS=openwith,desktopicon")
InPlace $newDir $newLinks "new"
InPlace $oldDir $oldLinks "old"
Need ((Prints $oldDir) -eq $before) "every file of the old copy is the same as before"
OldOpenWith
$cmd = (Get-ItemProperty "$classes\HEM.CounterWave.$NewVersion\shell\open\command")."(default)"
Need ($cmd -like "*$newDir\$exeName*") "new Open-with entry starts the new copy"
Need (@(Get-ChildItem $removeList | Where-Object { "$($_.GetValue('DisplayName'))" -like "HEM CounterWave*" }).Count -eq 2) "Windows lists two copies, each with its own Uninstall"
Opens $oldDir $oldLinks[1] $oldTitle "2_old_beside_new"
Opens $newDir $newLinks[1] "HEM CounterWave Studio $NewVersion*" "3_new"

Write-Host "3. $NewVersion comes out again"
Quietly "$newDir\unins000.exe"
for ($i = 0; $i -lt 60 -and (Test-Path "$newDir\$exeName"); ++$i) { Start-Sleep -Milliseconds 500 }
Start-Sleep -Seconds 2
Need (-not (Test-Path "$newDir\$exeName")) "the new program is gone"
foreach ($l in $newLinks) { Need (-not (Test-Path $l)) "new shortcut is gone: $l" }
Need (-not (Test-Path "$classes\HEM.CounterWave.$NewVersion")) "new Open-with entry is gone"
InPlace $oldDir $oldLinks "old"
Need ((Prints $oldDir) -eq $before) "every file of the old copy is still the same"
OldOpenWith
Opens $oldDir $oldLinks[1] $oldTitle "4_old_after"

Write-Host "4. The old version comes out (cleaning up the test machine)"
Quietly "$oldDir\unins000.exe"
for ($i = 0; $i -lt 60 -and (Test-Path "$oldDir\$exeName"); ++$i) { Start-Sleep -Milliseconds 500 }
Start-Sleep -Seconds 2
if (Test-Path $oldDir) { Remove-Item -Recurse -Force $oldDir }
if (Test-Path $newDir) { Remove-Item -Recurse -Force $newDir }
Write-Host "SIDE BY SIDE OK: old copy untouched, both windows opened"
exit 0
