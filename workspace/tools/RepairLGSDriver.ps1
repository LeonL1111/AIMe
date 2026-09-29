param(
    [switch]$DryRun
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$projectDirectory = Get-Item -LiteralPath $PSScriptRoot
while (-not (Test-Path -LiteralPath (Join-Path $projectDirectory.FullName 'AIMe.json'))) {
    $projectDirectory = $projectDirectory.Parent
    if ($null -eq $projectDirectory) { throw 'AIMe.json not found' }
}
$metadataPath = Join-Path $PSScriptRoot '..\VERSION.json'
$versionDirectory = Split-Path -Parent $PSScriptRoot
if (-not (Test-Path -LiteralPath $metadataPath)) {
    $metadataPath = Join-Path $projectDirectory.FullName 'AIMe.json'
    $metadata = Get-Content -LiteralPath $metadataPath -Raw -Encoding UTF8 | ConvertFrom-Json
    $versionDirectory = Join-Path $projectDirectory.FullName "build\dev\$($metadata.version)"
} else {
    $metadata = Get-Content -LiteralPath $metadataPath -Raw -Encoding UTF8 | ConvertFrom-Json
}
$driverTools = Join-Path $projectDirectory.FullName "shared\runtime\$($metadata.runtime)\driver-tools"
$installerPath = Join-Path $driverTools 'LGS.v9.02.65_x64.exe'
$extractedSetupPath = Join-Path $driverTools 'LGS_9.02.65_extracted\1-LGS-x64\Setup.exe'
$tempSetupPath = Join-Path $env:LOCALAPPDATA "Temp\Logitech\Logitech_Gaming_Software_1\1-LGS-x64\Setup.exe"
$reportDir = Join-Path $versionDirectory 'data\driver-repair'
$latestReportPath = Join-Path $reportDir "latest.md"
$logPath = Join-Path $reportDir ("repair_{0}.log" -f (Get-Date -Format "yyyyMMdd_HHmmss"))
$probePath = Join-Path $driverTools 'AIMeDriverProbe.exe'
$result = "FAILED"
$selectedSetupPath = ""
$probeOutput = @()
$errors = New-Object System.Collections.Generic.List[string]

function Test-IsAdmin {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

function Write-RepairLog {
    param([string]$Message)
    $line = "[{0}] {1}" -f (Get-Date -Format "yyyy-MM-dd HH:mm:ss"), $Message
    Write-Host $line
    Add-Content -LiteralPath $logPath -Encoding UTF8 -Value $line
}

function Stop-LogitechInstallerProcesses {
    foreach ($name in @("AIMe", "LCore", "LCoreService", "MSetup")) {
        Get-Process -Name $name -ErrorAction SilentlyContinue | ForEach-Object {
            Write-RepairLog ("Stopping process {0} ({1})" -f $_.ProcessName, $_.Id)
            if (-not $DryRun) {
                Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue
            }
        }
    }

    Get-Process -Name "Setup" -ErrorAction SilentlyContinue | ForEach-Object {
        $path = ""
        try {
            $path = $_.Path
        } catch {
            $path = ""
        }
        if ($path -like "*Logitech*" -or $path -like "*Logitech_Gaming_Software*") {
            Write-RepairLog ("Stopping Logitech setup process {0} ({1})" -f $_.ProcessName, $_.Id)
            if (-not $DryRun) {
                Stop-Process -Id $_.Id -Force -ErrorAction SilentlyContinue
            }
        }
    }
}

function Resolve-LgsSetup {
    if (Test-Path -LiteralPath $extractedSetupPath) {
        return $extractedSetupPath
    }
    if (Test-Path -LiteralPath $tempSetupPath) {
        return $tempSetupPath
    }
    return ""
}

function Try-ExtractOuterInstaller {
    if (-not (Test-Path -LiteralPath $installerPath)) {
        throw "Missing installer: $installerPath"
    }

    Write-RepairLog "Inner setup is missing. Launching outer installer once to extract files."
    if ($DryRun) {
        return
    }

    $outer = Start-Process -FilePath $installerPath -PassThru
    $deadline = (Get-Date).AddSeconds(90)
    while ((Get-Date) -lt $deadline) {
        if (Test-Path -LiteralPath $tempSetupPath) {
            break
        }
        Start-Sleep -Milliseconds 500
    }

    Stop-LogitechInstallerProcesses
    if ($outer -and -not $outer.HasExited) {
        Stop-Process -Id $outer.Id -Force -ErrorAction SilentlyContinue
    }

    if (-not (Test-Path -LiteralPath $tempSetupPath)) {
        throw "Outer installer did not expose inner setup: $tempSetupPath"
    }

    $extractRoot = Split-Path -Parent (Split-Path -Parent $extractedSetupPath)
    $tempRoot = Split-Path -Parent (Split-Path -Parent $tempSetupPath)
    New-Item -ItemType Directory -Path $extractRoot -Force | Out-Null
    robocopy $tempRoot $extractRoot /E /NFL /NDL /NJH /NJS /NP | Out-Null
    if ($LASTEXITCODE -gt 7) {
        throw "Failed to copy extracted LGS files to D drive."
    }
}

function Invoke-LgsInstall {
    param([string]$SetupPath)
    if (-not (Test-Path -LiteralPath $SetupPath)) {
        throw "Missing inner setup: $SetupPath"
    }

    Write-RepairLog "Running LGS inner setup silently."
    Write-RepairLog "Setup: $SetupPath"
    Write-RepairLog "Arguments: /standalone /language:2052 /silent /nolcore"
    if ($DryRun) {
        return
    }

    $process = Start-Process -FilePath $SetupPath `
        -ArgumentList @("/standalone", "/language:2052", "/silent", "/nolcore") `
        -Wait `
        -PassThru

    if ($process.ExitCode -ne 0) {
        throw "LGS setup failed with exit code $($process.ExitCode)"
    }
}

function Restart-LogitechService {
    $service = Get-Service -Name "LogiRegistryService" -ErrorAction SilentlyContinue
    if (-not $service) {
        Write-RepairLog "LogiRegistryService not found after install."
        return
    }

    Write-RepairLog "Setting LogiRegistryService startup type to Automatic."
    if (-not $DryRun) {
        Set-Service -Name "LogiRegistryService" -StartupType Automatic
    }

    Write-RepairLog "Starting LogiRegistryService."
    if (-not $DryRun) {
        Start-Service -Name "LogiRegistryService" -ErrorAction SilentlyContinue
    }
}

function Test-LgsFiles {
    $required = @(
        "C:\Program Files\Logitech Gaming Software\LCore.exe",
        "C:\Windows\System32\drivers\LGBusEnum.sys",
        "C:\Windows\System32\drivers\LGJoyXlCore.sys",
        "C:\Program Files\Logitech Gaming Software\Drivers\VirtualBus\LGVirHid.sys",
        "C:\Program Files\Logitech Gaming Software\Drivers\LGSHidFilter\LGSHidFilt.sys",
        "C:\Program Files\Logitech Gaming Software\Drivers\LGSHidFilter\LGSUsbFilt.sys"
    )

    $missing = @()
    foreach ($path in $required) {
        if (-not (Test-Path -LiteralPath $path)) {
            $missing += $path
        }
    }
    return $missing
}

function Invoke-DriverProbe {
    if (-not (Test-Path -LiteralPath $probePath)) {
        Write-RepairLog "Driver probe not found, skipping probe: $probePath"
        return @()
    }

    Write-RepairLog "Running IbInputSimulator driver probe."
    if ($DryRun) {
        return @("DryRun: probe skipped")
    }

    return & $probePath 2>&1
}

function Write-Report {
    param(
        [string]$Status,
        [string[]]$MissingFiles,
        [string[]]$ProbeLines
    )

    $registryVersion = ""
    $registryInstallDir = ""
    try {
        $reg = Get-ItemProperty -Path "HKLM:\SOFTWARE\Logitech\Logitech Gaming Software" -ErrorAction SilentlyContinue
        if ($reg) {
            $registryVersion = [string]$reg.version
            $registryInstallDir = [string]$reg.InstallDir
        }
    } catch {
        $errors.Add("Registry read failed: $($_.Exception.Message)") | Out-Null
    }

    $serviceStatus = ""
    try {
        $service = Get-Service -Name "LogiRegistryService" -ErrorAction SilentlyContinue
        if ($service) {
            $serviceStatus = "{0} / {1}" -f $service.Status, $service.StartType
        }
    } catch {
        $errors.Add("Service read failed: $($_.Exception.Message)") | Out-Null
    }

    $content = New-Object System.Collections.Generic.List[string]
    $content.Add("# LGS Driver Repair Report")
    $content.Add("")
    $content.Add(("- Time: {0}" -f (Get-Date -Format "yyyy-MM-dd HH:mm:ss")))
    $content.Add(("- Result: {0}" -f $Status))
    $content.Add(("- Dry run: {0}" -f [bool]$DryRun))
    $content.Add(("- Installer package: {0}" -f $installerPath))
    $content.Add(("- D drive extracted setup: {0}" -f $extractedSetupPath))
    $content.Add(("- Selected setup: {0}" -f $selectedSetupPath))
    $content.Add('- Main install dir: C:\Program Files\Logitech Gaming Software')
    $content.Add(("- Registry version: {0}" -f $registryVersion))
    $content.Add(("- Registry install dir: {0}" -f $registryInstallDir))
    $content.Add(("- Service LogiRegistryService: {0}" -f $serviceStatus))
    $content.Add(("- Log file: {0}" -f $logPath))
    $content.Add("")
    $content.Add("## System-level writes expected")
    $content.Add("")
    $content.Add('- C:\Program Files\Logitech Gaming Software')
    $content.Add('- C:\Windows\System32\drivers')
    $content.Add('- HKLM:\SOFTWARE\Logitech\Logitech Gaming Software')
    $content.Add('- HKLM:\SYSTEM\CurrentControlSet\Services Logitech driver/service entries')
    $content.Add("")
    $content.Add("## Missing required files")
    $content.Add("")
    if ($MissingFiles.Count -eq 0) {
        $content.Add("- None")
    } else {
        foreach ($path in $MissingFiles) {
            $content.Add(("- {0}" -f $path))
        }
    }
    $content.Add("")
    $content.Add("## Driver probe")
    $content.Add("")
    if ($ProbeLines.Count -eq 0) {
        $content.Add("- Probe not available or produced no output.")
    } else {
        foreach ($line in $ProbeLines) {
            $content.Add(("- {0}" -f $line))
        }
    }
    $content.Add("")
    $content.Add("## Errors")
    $content.Add("")
    if ($errors.Count -eq 0) {
        $content.Add("- None")
    } else {
        foreach ($entry in $errors) {
            $content.Add(("- {0}" -f $entry))
        }
    }

    Set-Content -LiteralPath $latestReportPath -Encoding UTF8 -Value $content
}

if (-not (Test-IsAdmin)) {
    New-Item -ItemType Directory -Path $reportDir -Force | Out-Null
    $quotedScriptPath = '"' + $PSCommandPath + '"'
    $arguments = @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", $quotedScriptPath)
    if ($DryRun) {
        $arguments += "-DryRun"
    }
    Write-Host "Requesting administrator permission..."
    $proc = Start-Process -FilePath "powershell.exe" -ArgumentList $arguments -Verb RunAs -Wait -PassThru
    exit $proc.ExitCode
}

New-Item -ItemType Directory -Path $reportDir -Force | Out-Null
New-Item -ItemType File -Path $logPath -Force | Out-Null

try {
    Write-RepairLog "Starting LGS driver repair."
    Write-RepairLog "DryRun: $DryRun"

    Stop-LogitechInstallerProcesses

    $selectedSetupPath = Resolve-LgsSetup
    if (-not $selectedSetupPath) {
        Try-ExtractOuterInstaller
        $selectedSetupPath = Resolve-LgsSetup
    }
    if (-not $selectedSetupPath) {
        throw "Unable to resolve LGS inner setup."
    }

    Invoke-LgsInstall -SetupPath $selectedSetupPath
    Restart-LogitechService

    $missing = Test-LgsFiles
    foreach ($path in $missing) {
        Write-RepairLog "Missing required file: $path"
    }

    $probeOutput = @(Invoke-DriverProbe)
    foreach ($line in $probeOutput) {
        Write-RepairLog "Probe: $line"
    }

    $probeText = $probeOutput -join "`n"
    if ($missing.Count -eq 0 -and ($probeText -match "Logitech=0 Success" -or -not (Test-Path -LiteralPath $probePath))) {
        $result = "SUCCESS"
    } else {
        $result = "FAILED"
        if ($probeText -notmatch "Logitech=0 Success" -and (Test-Path -LiteralPath $probePath)) {
            $errors.Add("Probe did not report Logitech=0 Success.") | Out-Null
        }
    }

    Write-RepairLog "Result: $result"
    Write-Report -Status $result -MissingFiles $missing -ProbeLines $probeOutput
    if ($result -ne "SUCCESS") {
        exit 1
    }
    exit 0
} catch {
    $errors.Add($_.Exception.Message) | Out-Null
    Write-RepairLog ("ERROR: {0}" -f $_.Exception.Message)
    Write-Report -Status "FAILED" -MissingFiles @() -ProbeLines $probeOutput
    exit 1
}
