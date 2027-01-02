@echo off
rem Double-click, or drop your disc image (or extracted game folder) onto this file.
if "%~1"=="" (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1"
) else (
    powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0setup.ps1" -Source "%~1"
)
pause
