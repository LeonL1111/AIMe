param(
    [ValidateSet('build','version','sync','dev-build','dev-prepare','dev-sync','dev-run','release-candidate','sign-candidate','internal-zip','signed-zip','verify-local','recover-local','finalize-local')][string]$Action = 'version',
    [ValidateSet('desktop','core','affected','python')][string]$Target = 'affected',
    [switch]$Explain,
    [string]$Channel = 'default',
    [ValidateSet('desktop','core')][string]$Component = 'desktop',
    [switch]$RestartGui,
    [switch]$Smoke,
    [string]$CandidateId,
    [string]$Acceptance,
    [string]$PreviousZip,
    [string]$LabDirectory,
    [switch]$AllowInteractiveTrust,
    [string]$Version,
    [string]$Inherit
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$metadata = Get-Content -LiteralPath (Join-Path $root 'AIMe.json') -Raw -Encoding UTF8 | ConvertFrom-Json
if ($metadata.runtime -notmatch '^r[0-9]+$') { throw 'Invalid runtime identifier' }
$python = Join-Path $root "shared\runtime\$($metadata.runtime)\python\python.exe"
$arguments = @('-I', '-B', '-X', 'utf8', (Join-Path $PSScriptRoot 'aime.py'), $Action)
if ($Action -eq 'dev-build') { $arguments += $Target }
if ($Explain) { $arguments += '--explain' }
if ($Action -in @('dev-build','dev-prepare','dev-sync','dev-run','release-candidate','sign-candidate','internal-zip','signed-zip','verify-local','recover-local','finalize-local')) { $arguments += @('--channel', $Channel) }
if ($Action -eq 'dev-run') { $arguments += @('--component', $Component) }
if ($RestartGui) { $arguments += '--restart-gui' }
if ($Smoke) { $arguments += '--smoke' }
if ($CandidateId) { $arguments += @('--candidate-id', $CandidateId) }
if ($Acceptance) { $arguments += @('--acceptance', $Acceptance) }
if ($PreviousZip) { $arguments += @('--previous-zip', $PreviousZip) }
if ($LabDirectory) { $arguments += @('--lab-directory', $LabDirectory) }
if ($AllowInteractiveTrust) { $arguments += '--allow-interactive-trust' }
if ($Version) { $arguments += @('--version', $Version) }
if ($Inherit) { $arguments += @('--inherit', $Inherit) }
& $python @arguments
exit $LASTEXITCODE
