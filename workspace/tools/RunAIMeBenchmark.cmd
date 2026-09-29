@echo off
setlocal EnableExtensions
set "BENCHMARK_ARGS=%*"
if not "%~1"=="" goto python_lookup
echo Optional manual distance: --distance-m 25.0 ^(recorded only; not used by tracking^).
echo.
echo Select Benchmark scenario:
echo   1. Walking
echo   2. ADAD Reversal
echo   3. Angle Hold
echo   4. Static Fire
echo   5. Live observational
choice /C 12345 /N /M "Scenario [1-5]: "
if errorlevel 5 goto set_live
if errorlevel 4 goto set_static
if errorlevel 3 goto set_angle
if errorlevel 2 goto set_adad
set "SCENARIO=walking"
goto scenario_ready
:set_adad
set "SCENARIO=adad_reversal"
goto scenario_ready
:set_angle
set "SCENARIO=angle_hold"
goto scenario_ready
:set_static
set "SCENARIO=static_fire"
goto scenario_ready
:set_live
set "SCENARIO=live_observational"
:scenario_ready
set "BENCHMARK_ARGS=--duration-sec 1800 --target current --scenario %SCENARIO% --game-sensitivity 1.0 --tracking-strength 1.0"

:python_lookup
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0RunAIMeTool.ps1" -Tool benchmark %BENCHMARK_ARGS%
exit /b %ERRORLEVEL%
