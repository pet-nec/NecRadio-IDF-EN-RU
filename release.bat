@echo off
rem NecRadio release. All steps and messages live in tools\release.ps1.
rem This file stays ASCII only: with chcp 65001 cmd.exe misreads lines with
rem Russian text in a .bat (it ran fragments of them and skipped the version
rem question). PowerShell asks the version and runs publish.bat when needed.
setlocal EnableExtensions
chcp 65001 >nul
cd /d "%~dp0"
title NecRadio release
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\release.ps1"
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%
