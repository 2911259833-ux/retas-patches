param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$recipe = Get-Content (Join-Path $PSScriptRoot plugin.json) -Raw | ConvertFrom-Json
$exe = $recipe.files | Where-Object { $_ -like '*.exe' }
& "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /optimize+ /platform:x64 /target:exe "/out:$(Join-Path $OutputDirectory $exe)" (Join-Path $PSScriptRoot '../raster-neural/launcher.cs')
if ($LASTEXITCODE -ne 0) { throw 'x64 recognition launcher build failed' }

$shared = Join-Path $PSScriptRoot '../raster-neural'
$source = [IO.File]::ReadAllText((Join-Path $shared 'vulkan.py')) + [Environment]::NewLine + [IO.File]::ReadAllText((Join-Path $shared 'StylosRasterLines.py'))
[IO.File]::WriteAllText((Join-Path $OutputDirectory ($exe -replace '\.exe$','.py')),$source)