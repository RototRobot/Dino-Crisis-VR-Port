@echo off
setlocal
rem Builds the Dino Crisis VR d3d9 proxy.
rem
rem The game is 32-bit, so this must be a 32-bit DLL. Static CRT (/MT) keeps it
rem to a single file with no redistributable to install.

set "ROOT=%~dp0"
set "OUT=%ROOT%build"

if not exist "%OUT%" mkdir "%OUT%"

call "%ROOT%msvc.bat"
if errorlevel 1 exit /b 1

set SRC=
set SRC=%SRC% "%ROOT%src\proxy\dllmain.cpp"
set SRC=%SRC% "%ROOT%src\proxy\proxy_d3d9.cpp"
set SRC=%SRC% "%ROOT%src\proxy\proxy_device.cpp"
set SRC=%SRC% "%ROOT%src\common\log.cpp"
set SRC=%SRC% "%ROOT%src\common\config.cpp"
set SRC=%SRC% "%ROOT%src\common\watchdog.cpp"
set SRC=%SRC% "%ROOT%src\common\safety.cpp"
set SRC=%SRC% "%ROOT%src\common\diag.cpp"
set SRC=%SRC% "%ROOT%src\re\game_image.cpp"
set SRC=%SRC% "%ROOT%src\re\vb_shadow.cpp"
set SRC=%SRC% "%ROOT%src\re\capture.cpp"
set SRC=%SRC% "%ROOT%src\vr\gte_view.cpp"
set SRC=%SRC% "%ROOT%src\vr\hands.cpp"
set SRC=%SRC% "%ROOT%src\vr\gun_model.cpp"
set SRC=%SRC% "%ROOT%src\vr\body_model.cpp"
set SRC=%SRC% "%ROOT%src\vr\creature_model.cpp"
set SRC=%SRC% "%ROOT%src\vr\mod_files.cpp"
set SRC=%SRC% "%ROOT%src\vr\stereo.cpp"
set SRC=%SRC% "%ROOT%src\vr\vr_session.cpp"
set SRC=%SRC% "%ROOT%src\vr\vr_submit.cpp"
set SRC=%SRC% "%ROOT%src\vr\eye_frames.cpp"
set SRC=%SRC% "%ROOT%src\vr\culling.cpp"
set SRC=%SRC% "%ROOT%src\vr\vr_input.cpp"
set SRC=%SRC% "%ROOT%src\vr\comfort.cpp"
set SRC=%SRC% "%ROOT%src\vr\window_view.cpp"
set SRC=%SRC% "%ROOT%src\vr\god_research.cpp"
set SRC=%SRC% "%ROOT%src\vr\god_hands.cpp"
set SRC=%SRC% "%ROOT%src\vr\held_pose.cpp"
set SRC=%SRC% "%ROOT%src\vr\screenshot.cpp"
set SRC=%SRC% "%ROOT%src\vr\vr_menu.cpp"
set SRC=%SRC% "%ROOT%src\vr\guide.cpp"
set SRC=%SRC% "%ROOT%src\vr\post.cpp"
set SRC=%SRC% "%ROOT%src\vr\replay.cpp"
set SRC=%SRC% "%ROOT%src\vr\controller_hands.cpp"
set SRC=%SRC% "%ROOT%src\vr\steamvr_input.cpp"
set SRC=%SRC% "%ROOT%src\vr\hand_debug.cpp"
set SRC=%SRC% "%ROOT%src\vr\gun_setup.cpp"
set SRC=%SRC% "%ROOT%src\vr\problems.cpp"
set SRC=%SRC% "%ROOT%src\vr\quick_save.cpp"
set SRC=%SRC% "%ROOT%src\vr\tour.cpp"
set SRC=%SRC% "%ROOT%src\vr\ammo_finder.cpp"
set SRC=%SRC% "%ROOT%src\vr\ammo_wrist.cpp"
set SRC=%SRC% "%ROOT%src\vr\health_wrist.cpp"
set SRC=%SRC% "%ROOT%src\vr\state_watch.cpp"
set SRC=%SRC% "%ROOT%src\vr\grip_pose.cpp"
set SRC=%SRC% "%ROOT%src\vr\depth_recover.cpp"
set SRC=%SRC% "%ROOT%src\vr\head_camera.cpp"

rem OpenVR headers only: openvr_api.dll is loaded at run time. d3d9_vr.h
rem (our DXVK fork's interop) pulls in Vulkan's header.
set "OPENVR=%ROOT%third_party\openvr\headers"
set "VKINC="
for /d %%D in ("C:\VulkanSDK\*") do set "VKINC=%%D\Include"
if not defined VKINC (
    echo ERROR: the Vulkan SDK ^(C:\VulkanSDK^) is needed for its headers.
    exit /b 1
)

set CFLAGS=/nologo /I"%OPENVR%" /I"%VKINC%" /c /EHsc /MT /O2 /Oy- /W4 /std:c++17 /DWIN32 /DNDEBUG /D_CRT_SECURE_NO_WARNINGS /Fo"%OUT%\\"
set LFLAGS=/nologo /DLL /MACHINE:X86 /SAFESEH:NO /DEF:"%ROOT%src\proxy\d3d9.def" /OUT:"%OUT%\d3d9.dll"

echo Compiling...
del /q "%OUT%\*.obj" 2>nul
cl %CFLAGS% %SRC%
if errorlevel 1 (
    echo BUILD FAILED ^(compile^)
    exit /b 1
)

echo Linking...
rem Deliberately NOT linking d3d9.lib: this DLL *is* d3d9.dll. Every entry
rem point is resolved from the backend with GetProcAddress instead.
link %LFLAGS% "%OUT%\*.obj" dxguid.lib user32.lib gdi32.lib kernel32.lib
if errorlevel 1 (
    echo BUILD FAILED ^(link^)
    exit /b 1
)

echo.
echo Built: %OUT%\d3d9.dll
exit /b 0
