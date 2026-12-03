param([Parameter(Mandatory=$true)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$bash = if ($env:RETAS_MSYS_BASH) { $env:RETAS_MSYS_BASH } else { 'C:\msys64\usr\bin\bash.exe' }
$work = Join-Path $OutputDirectory 'ffmpeg-build'
New-Item -ItemType Directory -Force $work | Out-Null
# An offline source mirror is accepted only after the build script checks its digest.
if ($env:RETAS_FFMPEG_SOURCE) {
    Copy-Item -LiteralPath $env:RETAS_FFMPEG_SOURCE -Destination (Join-Path $work 'ffmpeg-7.1.3.tar.xz')
}
& $bash ((Join-Path $PSScriptRoot 'build-ffmpeg.sh') -replace '\\','/') $OutputDirectory $work
if ($LASTEXITCODE -ne 0) { throw 'LGPL FFmpeg build failed' }
