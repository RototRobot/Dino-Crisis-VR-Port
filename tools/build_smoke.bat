@echo off
rem Builds the smoke test (tools\smoke.cpp -> build\smoke.exe): it loads the
rem proxy, creates a device on a hidden window, draws through it and presents,
rem exercising the VR submit path with SteamVR running and no game.
rem Usage: build\smoke.exe <path to d3d9.dll> <frames> <ms per frame>
setlocal
set "ROOT=%~dp0..\"
call "%ROOT%msvc.bat" || exit /b 1
if not exist "%ROOT%build" mkdir "%ROOT%build"
cl /nologo /O2 /EHsc /Fo"%ROOT%build\smoke.obj" /Fe"%ROOT%build\smoke.exe" "%ROOT%tools\smoke.cpp" user32.lib >nul
if errorlevel 1 (
    echo ERROR: smoke test build failed.
    exit /b 1
)
echo Built: %ROOT%build\smoke.exe
