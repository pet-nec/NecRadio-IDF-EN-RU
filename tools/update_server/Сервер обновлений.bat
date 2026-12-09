@echo off
rem NecRadio update server. Folder = first argument, default ..\..\bin
rem (flash.ps1 writes NecRadio-update.bin there). For a network folder change
rem the DEFAULT line below, e.g.  set DEFAULT=\\PC\share\NecRadio
chcp 65001 >nul
set DEFAULT=%~dp0..\..\bin
set FOLDER=%~1
if "%FOLDER%"=="" set FOLDER=%DEFAULT%
title NecRadio update server
python -I "%~dp0update_server.py" "%FOLDER%" 8070
pause
