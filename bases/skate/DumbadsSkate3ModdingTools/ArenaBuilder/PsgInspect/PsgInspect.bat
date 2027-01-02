@echo off
rem Double-click launcher for PsgInspect. Opens the visual node-graph with a file picker.
cd /d "%~dp0"
start "" pythonw -m psginspect
