@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0supervisor\Invoke-Suite.ps1" -Suite baseline %*
