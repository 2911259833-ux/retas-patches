# Compatibility entry point for the existing PowerShell installers.
param(
    [Parameter(Mandatory)][string]$Folder,
    [Parameter(Mandatory)][string]$Plugin,
    [Parameter(Mandatory)][string]$ArchiveName,
    [string]$Package,
    [switch]$Uninstall
)
$ErrorActionPreference = 'Stop'
$manager = Join-Path $Folder 'StylosPluginManager.exe'
if (!(Test-Path -LiteralPath $manager -PathType Leaf)) {
    throw 'Install the Stylos Plugin Manager in the selected Stylos directory first.'
}
if ($Uninstall) {
    & $manager --uninstall $Folder $Plugin | Out-Host
} else {
    if (!$Package) {
        $stem = [IO.Path]::GetFileNameWithoutExtension($ArchiveName)
        $pattern = '^' + [regex]::Escape($stem) + '-(\d+\.\d+\.\d+)\.zip$'
        foreach ($dir in @($PSScriptRoot, (Join-Path (Split-Path -Parent $PSScriptRoot) 'packages'))) {
            if (!(Test-Path -LiteralPath $dir -PathType Container)) { continue }
            $candidates = Get-ChildItem -LiteralPath $dir -File -Filter "$stem-*.zip" |
                Where-Object { $_.Name -match $pattern } |
                Sort-Object { [version]([regex]::Match($_.Name,$pattern).Groups[1].Value) } -Descending
            $Package = $candidates | Select-Object -First 1 -ExpandProperty FullName
            if ($Package) { break }
            $legacy = Join-Path $dir $ArchiveName
            if (Test-Path -LiteralPath $legacy -PathType Leaf) { $Package = $legacy; break }
        }
        if (!$Package) {throw "Supply -Package with the path to $ArchiveName."}
    }
    & $manager --install $Folder (Get-Item -LiteralPath $Package).FullName | Out-Host
}
if ($LASTEXITCODE -ne 0) {throw "Stylos Plugin Manager failed ($LASTEXITCODE)."}
