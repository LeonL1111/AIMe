param(
    [ValidateSet('build','version','sync')][string]$Action = 'version',
    [string]$Version,
    [string]$Inherit,
    [switch]$LocalOnly
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$metadata = Get-Content -LiteralPath (Join-Path $root 'AIMe.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if ($metadata.runtime -notmatch '^r[0-9]+$') { throw 'Invalid runtime identifier' }
$python = Join-Path $root "shared\runtime\$($metadata.runtime)\python\python.exe"
$arguments = @('-B', (Join-Path $PSScriptRoot 'aime.py'), $Action)
if ($Version) { $arguments += @('--version', $Version) }
if ($Inherit) { $arguments += @('--inherit', $Inherit) }
if ($LocalOnly) { $arguments += '--local-only' }
& $python @arguments
exit $LASTEXITCODE
