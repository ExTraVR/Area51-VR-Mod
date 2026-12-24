@echo off
title Area 51 PCVR Mod
if exist "%~dp0Setup\setup.ps1" goto run
echo The setup files are missing.
echo.
echo Right-click the zip, choose "Extract All", and run this file from the extracted folder.
echo.
pause
exit /b 1
:run
echo Opening the installer...
start "" powershell -NoProfile -STA -WindowStyle Hidden -ExecutionPolicy Bypass -File "%~dp0Setup\setup.ps1"
