@echo off
setlocal enabledelayedexpansion
rem Installs the proxy into the game folder, or removes it again.
rem
rem   install.bat                 install build\d3d9.dll, our DXVK fork, OpenVR and the
rem                               bundled model packs (+ dcvr.ini if absent)
rem   install.bat uninstall       remove what this put there
rem   install.bat [cmd] <folder>  a game folder other than GOG's default
rem
rem Nothing in the original install is modified. A d3d9.dll already in the
rem folder that is not ours is never replaced.

set "ROOT=%~dp0"
set "GAME=C:\GOG Games\Dino Crisis"
if not "%~2"=="" set "GAME=%~2"

if not exist "!GAME!\DINO.exe" (
    echo ERROR: DINO.exe not found in:
    echo   !GAME!
    exit /b 1
)

if /i "%~1"=="uninstall" goto :uninstall

if not exist "!ROOT!build\d3d9.dll" (
    echo ERROR: build\d3d9.dll not found. Run build.bat first.
    exit /b 1
)
if exist "!GAME!\d3d9.dll" if not exist "!GAME!\dcvr.installed" (
    echo ERROR: a d3d9.dll is already in the game folder and it is not ours.
    exit /b 1
)
copy /y "!ROOT!build\d3d9.dll" "!GAME!\d3d9.dll" >nul
if errorlevel 1 (
    echo ERROR: could not copy d3d9.dll into the game folder. Is the game still running?
    exit /b 1
)
if not exist "!GAME!\dcvr.ini" copy /y "!ROOT!dcvr.ini" "!GAME!\dcvr.ini" >nul
rem The VR runtime pieces: our DXVK fork (the Vulkan path to SteamVR) and
rem OpenVR. Ours, so always refreshed.
copy /y "!ROOT!third_party\dxvk\d3d9_dxvk.dll" "!GAME!\d3d9_dxvk.dll" >nul
copy /y "!ROOT!third_party\openvr\bin\win32\openvr_api.dll" "!GAME!\openvr_api.dll" >nul
rem Model packs bundled with the mod (mods\player\<slot>\<pack>): copied in, files of the
rem same name refreshed, the player's own packs left alone.
if exist "!ROOT!mods" xcopy /e /i /y /q "!ROOT!mods" "!GAME!\mods" >nul
echo installed by install.bat> "!GAME!\dcvr.installed"
echo Installed into !GAME!
exit /b 0

:uninstall
if not exist "!GAME!\dcvr.installed" (
    echo Nothing of ours is installed there.
    exit /b 0
)
del /q "!GAME!\d3d9.dll" "!GAME!\d3d9_dxvk.dll" "!GAME!\openvr_api.dll" "!GAME!\dcvr.installed" 2>nul
rem The bundled packs only; the player's own stay.
for /d %%S in ("!ROOT!mods\player\*") do for /d %%P in ("%%S\*") do (
    if exist "!GAME!\mods\player\%%~nxS\%%~nxP" rmdir /s /q "!GAME!\mods\player\%%~nxS\%%~nxP"
)
echo Removed. dcvr.ini, dcvr.log and capture files are left in place.
exit /b 0
