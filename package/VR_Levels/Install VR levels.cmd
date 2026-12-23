@echo off
title Area 51 PCVR Mod
echo Installing the VR checkpoints and level fixes...
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0patcher.ps1"
set RESULT=%ERRORLEVEL%
echo.
if not defined A51_AUTOMATED_TEST pause
exit /b %RESULT%
