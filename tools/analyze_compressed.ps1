# Analyze an MP3/M4A/OGG/FLAC song with CounterWave (Windows PowerShell).
# CounterWave reads WAV only, so this decodes to 32-bit float WAV with ffmpeg, then
# runs `counterwave_cli analyze`. The original file is never touched.
# Usage: .\tools\analyze_compressed.ps1 -Song "C:\Music\song.mp3" [-OutDir folder] [-Cli path\counterwave_cli.exe]
# Note: lossy formats add their own artifacts (lowpass cutoff, pre-echo on sharp hits),
# so results describe the decoded file, not necessarily Suno's original render.
param(
  [Parameter(Mandatory = $true)][string]$Song,
  [string]$OutDir = "",
  [string]$Cli = ""
)
$ErrorActionPreference = "Stop"
if (-not (Get-Command ffmpeg -ErrorAction SilentlyContinue)) { throw "ffmpeg not found on PATH" }
if ($Cli -eq "") {
  $root = Split-Path -Parent $PSScriptRoot
  $Cli = @("$root\build\Release\counterwave_cli.exe", "$root\build\counterwave_cli.exe") |
         Where-Object { Test-Path $_ } | Select-Object -First 1
  if (-not $Cli) { throw "counterwave_cli.exe not found; build first or pass -Cli" }
}
if ($OutDir -eq "") {
  $OutDir = Join-Path (Split-Path -Parent $Song) ("counterwave_" + [IO.Path]::GetFileNameWithoutExtension($Song))
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$wav = Join-Path $OutDir "decoded_f32.wav"
& ffmpeg -hide_banner -loglevel error -y -i $Song -map 0:a:0 -c:a pcm_f32le $wav
if ($LASTEXITCODE -ne 0) { throw "ffmpeg decode failed" }
& $Cli analyze $wav --json (Join-Path $OutDir "report.json") | Tee-Object -FilePath (Join-Path $OutDir "report.txt")
Write-Host "Results in: $OutDir"
