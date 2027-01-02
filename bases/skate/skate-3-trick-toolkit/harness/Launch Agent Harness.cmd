@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Launch-Agent-Harness.ps1"
if errorlevel 1 (
  echo.
  echo Agent harness failed. Read the error above.
  pause
)
