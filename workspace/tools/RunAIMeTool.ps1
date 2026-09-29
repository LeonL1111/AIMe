param(
    [Parameter(Mandatory)][ValidateSet('panel','benchmark')][string]$Tool,
    [Parameter(ValueFromRemainingArguments)][string[]]$ToolArguments
)
$ErrorActionPreference = 'Stop'
$projectDirectory = Get-Item -LiteralPath $PSScriptRoot
while (-not (Test-Path -LiteralPath (Join-Path $projectDirectory.FullName 'AIMe.json'))) {
    $projectDirectory = $projectDirectory.Parent
    if ($null -eq $projectDirectory) { throw 'AIMe.json not found' }
}
$metadataFile = Join-Path $PSScriptRoot '..\VERSION.json'
if (-not (Test-Path -LiteralPath $metadataFile)) {
    $metadataFile = Join-Path $projectDirectory.FullName 'AIMe.json'
}
$metadata = Get-Content -LiteralPath $metadataFile -Raw -Encoding UTF8 | ConvertFrom-Json
if ($metadata.runtime -notmatch '^r[0-9]+$') { throw 'Invalid runtime identifier' }
$pythonRoot = Join-Path $projectDirectory.FullName "shared\runtime\$($metadata.runtime)\python"
if ($Tool -eq 'panel') {
    $interpreter = Join-Path $pythonRoot 'pythonw.exe'
    $script = Join-Path $PSScriptRoot 'AIMeControlPanel.pyw'
    if (-not (Test-Path -LiteralPath $interpreter)) { throw "Missing runtime: $interpreter" }
    Start-Process -FilePath $interpreter -ArgumentList @('-B', ('"{0}"' -f $script)) -WindowStyle Hidden
} else {
    & (Join-Path $pythonRoot 'python.exe') -B (Join-Path $PSScriptRoot 'AIMeBenchmark.py') @ToolArguments
    exit $LASTEXITCODE
}
