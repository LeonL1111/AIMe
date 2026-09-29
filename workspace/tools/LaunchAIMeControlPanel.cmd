@echo off
setlocal EnableExtensions
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0RunAIMeTool.ps1" -Tool panel
exit /b %ERRORLEVEL%
