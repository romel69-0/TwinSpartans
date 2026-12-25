@echo off
setlocal
rem Builds the God of War mod loader into the folder GoW1-ModLoader:
rem gowc_modhook.dll (MSVC x64), and beside that folder GoW-ModLoader.exe, the launcher for both games (C#, .NET Framework 4).
if not defined VCINSTALLDIR for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set OUT=%~dp0GoW1-ModLoader
if not exist "%OUT%" mkdir "%OUT%"
if not exist "%~dp0obj" mkdir "%~dp0obj"
cd /d "%~dp0obj"
cl /nologo /O2 /MT /W3 /LD ..\src\modhook.c ..\src\port.c ..\src\levelmenu.c ..\src\spawner.c ..\src\items.c ..\src\heroheap.c ..\src\combat.c ..\src\gow2.c ..\src\gfxmenu.c ..\src\textures.c ..\src\texcheck.c ..\src\graphics.cpp ..\src\rtx.cpp /Fe:"%OUT%\gowc_modhook.dll" /link bcrypt.lib kernel32.lib user32.lib gdi32.lib d3d12.lib d3dcompiler.lib delayimp.lib /DELAYLOAD:d3d12.dll /DELAYLOAD:d3dcompiler_47.dll || exit /b 1
rem the ray tracing shaders need the SDK's newer compiler (graphics.hlsl is compiled by the game itself)
dxc -nologo -T vs_6_5 -E vs -Fo "%OUT%\rtx_vs.cso" "%OUT%\rtx.hlsl" || exit /b 1
dxc -nologo -T ps_6_5 -E trace -O3 -Fo "%OUT%\rtx_ps.cso" "%OUT%\rtx.hlsl" || exit /b 1
dxc -nologo -T ps_6_5 -E share -O3 -Fo "%OUT%\rtx_share.cso" "%OUT%\rtx.hlsl" || exit /b 1
dxc -nologo -T ps_6_5 -E suns -O3 -Fo "%OUT%\rtx_suns.cso" "%OUT%\rtx.hlsl" || exit /b 1
dxc -nologo -T cs_6_0 -E main -O3 -Fo "%OUT%\rtx_cs.cso" "%OUT%\normals.hlsl" || exit /b 1
del "%OUT%\gowc_modhook.lib" "%OUT%\gowc_modhook.exp" 2>nul
call "%~dp0ui.bat" || exit /b 1
call "%~dp0coop\build.bat" || exit /b 1
copy /y "%~dp0coop\out\gowc_coop.dll" "%OUT%" >nul || exit /b 1
call "%~dp0engine\build.bat" || exit /b 1
rem the same for the second game, in its own folder: one DLL for both, its own mods and settings
set OUT2=%~dp0GoW2-ModLoader
if not exist "%OUT2%\mods" mkdir "%OUT2%\mods"
copy /y "%OUT%\gowc_modhook.dll" "%OUT2%" >nul || exit /b 1
copy /y "%OUT%\*.cso" "%OUT2%" >nul
copy /y "%OUT%\*.hlsl*" "%OUT2%" >nul
if not exist "%OUT2%\graphics.ini" copy "%OUT%\graphics.ini" "%OUT2%" >nul
echo built
