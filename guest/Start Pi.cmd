@echo off
title Pi with Llama Share
if "%~1"=="" (
  powershell -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0start-pi.ps1"
) else (
  powershell -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0start-pi.ps1" -Folder "%~1."
)
echo.
pause
