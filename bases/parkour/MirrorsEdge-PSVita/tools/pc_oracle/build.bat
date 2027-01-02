@echo off
rem build.bat <output directory>  (x86, any VS 2019+ C++ toolset)
setlocal
if "%~1"=="" exit /b 2
if not defined VCVARS32 set "VCVARS32=%ProgramFiles(x86)%\Microsoft Visual Studio\2019\BuildTools\VC\Auxiliary\Build\vcvars32.bat"
call "%VCVARS32%" >nul || exit /b 1
set "SRC=%~dp0"
if not exist "%~1" mkdir "%~1"
cd /d "%~1" || exit /b 1
cl /nologo /std:c++17 /O2 /EHsc /MT /W3 /D_CRT_SECURE_NO_WARNINGS "%SRC%inject.cpp" /Fe:inject.exe /link user32.lib || exit /b 1
cl /nologo /std:c++17 /O2 /EHsc /MT /W3 /LD /arch:IA32 /D_CRT_SECURE_NO_WARNINGS "%SRC%recorder.cpp" "%SRC%guard.cpp" "%SRC%window_guard.cpp" "%SRC%engine.cpp" /Fe:recorder.dll /link user32.lib shell32.lib psapi.lib ws2_32.lib advapi32.lib || exit /b 1
