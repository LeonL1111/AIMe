@echo off
setlocal
set "AIME_ROOT=%~dp0"
set "REPAIR_SCRIPT=%AIME_ROOT%RepairLGSDriver.ps1"

if not exist "%REPAIR_SCRIPT%" (
    echo Missing repair script: %REPAIR_SCRIPT%
    pause
    exit /b 1
)

echo AIMe LGS driver repair
echo This will request administrator permission.
echo Report: this version's data\driver-repair\latest.md
echo.
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%REPAIR_SCRIPT%"
echo.
echo Finished. Press any key to close this window.
pause >nul
