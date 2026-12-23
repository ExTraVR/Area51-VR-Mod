@echo off
title Area 51 PCVR Mod
echo Putting the original levels back...
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0patcher.ps1" -Undo
set RESULT=%ERRORLEVEL%
echo.
if not defined A51_AUTOMATED_TEST pause
exit /b %RESULT%
