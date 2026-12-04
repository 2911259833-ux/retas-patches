param([Parameter(Mandatory)][string]$OutputDirectory)
$ErrorActionPreference = 'Stop'
$target = if ((rustc -vV) -match 'host: .*windows-gnu') { 'x86_64-pc-windows-gnu' } else { 'x86_64-pc-windows-msvc' }
$build = if ($env:CARGO_TARGET_DIR) { $env:CARGO_TARGET_DIR } else { Join-Path $PSScriptRoot 'target' }
cargo build --locked --release --target $target --target-dir $build --manifest-path (Join-Path $PSScriptRoot Cargo.toml)
if ($LASTEXITCODE) { throw '时间轴 x64 面板编译失败' }
Copy-Item -LiteralPath (Join-Path $build "$target/release/timeline-panel.exe") -Destination $OutputDirectory
$manifest = Join-Path $PSScriptRoot Cargo.toml
$metadata = cargo metadata --locked --format-version 1 --manifest-path $manifest --filter-platform $target | ConvertFrom-Json
if ($LASTEXITCODE) { throw 'Cannot collect component notices' }
$notices = foreach ($crate in $metadata.packages | Sort-Object name,version) {
    if (!$crate.source) { continue }
    "=== $($crate.name) $($crate.version) ($($crate.license)) ==="
    Get-ChildItem -LiteralPath (Split-Path $crate.manifest_path) -File |
        Where-Object Name -Match '^(LICENSE|COPYING|NOTICE)([-.].*)?$' |
        ForEach-Object { [IO.File]::ReadAllText($_.FullName) }
}
[IO.File]::WriteAllLines((Join-Path $OutputDirectory THIRD-PARTY.txt), [string[]]$notices)
