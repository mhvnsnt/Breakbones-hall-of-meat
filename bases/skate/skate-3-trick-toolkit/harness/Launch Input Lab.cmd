@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Launch-Input-Lab.ps1"
if errorlevel 1 (
  echo.
  echo Input Lab did not launch. Read the error above.
  pause
)
