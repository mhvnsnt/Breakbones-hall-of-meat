@echo off
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0supervisor\Invoke-Experiment.ps1" %*
