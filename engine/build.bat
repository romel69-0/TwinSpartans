@echo off
setlocal
rem Builds the GoW1 mod engine into the folder GoW1-ModEngine. It is apart from the mod loader and changes none of its files.
if not defined VCINSTALLDIR for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set OUT=%~dp0..\GoW1-ModEngine
if not exist "%OUT%\mods" mkdir "%OUT%\mods"
if not exist "%~dp0obj" mkdir "%~dp0obj"
cd /d "%~dp0obj"
ml64 /nologo /c ..\thunk.asm >nul || exit /b 1
cl /nologo /O2 /MT /W3 /EHsc /LD ..\engine.cpp thunk.obj /Fe:"%OUT%\gowc_engine.dll" /link chakrart.lib user32.lib gdi32.lib kernel32.lib || exit /b 1
del "%OUT%\gowc_engine.lib" "%OUT%\gowc_engine.exp" 2>nul
copy /y ..\api.js "%OUT%\api.js" >nul || exit /b 1
"%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe /platform:x64 /optimize+ /out:"%OUT%\GoW1-ModEngine.exe" ..\ModEngine.cs || exit /b 1
echo built
