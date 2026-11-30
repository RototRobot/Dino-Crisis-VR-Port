@echo off
setlocal
rem Compiles src\vr\post.hlsl into src\vr\post_ps.h (the eye colour pass's pixel shader, ps_2_0).
rem Run after changing post.hlsl; build.bat uses the header as it is.

set "ROOT=%~dp0.."
set "FXC="
for /f "delims=" %%f in ('dir /b /s "%ProgramFiles(x86)%\Windows Kits\10\bin\fxc.exe" 2^>nul ^| findstr /i "\\x86\\fxc.exe"') do set "FXC=%%f"
if not defined FXC (
    echo ERROR: fxc.exe not found ^(Windows 10 SDK^).
    exit /b 1
)
"%FXC%" /nologo /T ps_2_0 /E main /O3 /Vn kPostPs /Fh "%ROOT%\src\vr\post_ps.h" "%ROOT%\src\vr\post.hlsl"
