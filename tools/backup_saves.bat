@echo off
setlocal enabledelayedexpansion
rem Copies the game's saves to a dated folder, to keep test saves from points in the game.
rem
rem   backup_saves.bat                 asks for a short name (Enter: none)
rem   backup_saves.bat "before boss"   uses that name
rem   backup_saves.bat "" <folder>     a game folder other than GOG's default
rem
rem The copy goes in <game>\Save backups\<date> <time> <name>. To go back to one, copy its files
rem into <game>\Save with the game closed.

set "GAME=C:\GOG Games\Dino Crisis"
if not "%~2"=="" set "GAME=%~2"
if not exist "!GAME!\Save\*.dns" (
    echo No saves found in:
    echo   !GAME!\Save
    pause
    exit /b 1
)

set "NAME=%~1"
if "%~1"=="" (
    set /p "NAME=Name for this backup (Enter for none): "
)
rem Characters a folder name cannot hold become dashes.
for %%c in ("\" "/" ":" "*" "?" "<" ">" "|") do set "NAME=!NAME:%%~c=-!"

for /f %%t in ('powershell -NoProfile -Command "Get-Date -Format yyyy-MM-dd_HH-mm-ss"') do set "STAMP=%%t"
set "DEST=!GAME!\Save backups\!STAMP!"
if not "!NAME!"=="" set "DEST=!DEST! !NAME!"

mkdir "!DEST!" || (pause & exit /b 1)
copy /y "!GAME!\Save\*.*" "!DEST!\" >nul || (echo Copy failed. & pause & exit /b 1)
echo Saves copied to:
echo   !DEST!
if "%~1"=="" pause
