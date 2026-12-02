param([Parameter(Mandatory=$true)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
& zig cc -target x86-windows-msvc -nostdlib -nostdinc -fno-stack-protector -fexceptions -O2 -c "$PSScriptRoot/archive_guard.c" -o "$OutputDirectory/codec_guard.obj"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& zig cc -target x86-windows-gnu -march=pentium4 -O2 -s -shared -I "$PSScriptRoot/../.." "$PSScriptRoot/codec.c" "$PSScriptRoot/codec.def" "$OutputDirectory/codec_guard.obj" -lshell32 -o "$OutputDirectory/CelSave.dll"
exit $LASTEXITCODE
