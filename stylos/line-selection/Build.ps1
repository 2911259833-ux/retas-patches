param([Parameter(Mandatory)][string]$OutputDirectory)
if (!(Test-Path (Join-Path $OutputDirectory 'StylosLineSelection64.exe'))) {throw 'Missing x64 worker'}
