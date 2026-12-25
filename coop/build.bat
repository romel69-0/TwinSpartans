@echo off
setlocal
rem Builds gowc_coop.dll (and the test starter) into coop\out
if not defined VCINSTALLDIR for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist "%~dp0out" mkdir "%~dp0out"
if not exist "%~dp0obj" mkdir "%~dp0obj"
cd /d "%~dp0obj"
cl /nologo /O2 /MT /W3 /EHsc /std:c++17 /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS /LD ..\src\coop.cpp ..\src\mem.cpp ..\src\net.cpp ..\src\pose.cpp ..\src\ui.cpp /Fe:"..\out\gowc_coop.dll" /link user32.lib gdi32.lib shlwapi.lib ws2_32.lib ole32.lib oleaut32.lib uuid.lib bcrypt.lib || exit /b 1
cl /nologo /O2 /MT /D_CRT_SECURE_NO_WARNINGS ..\src\inject.c /Fe:"..\out\inject.exe" >nul || exit /b 1
cl /nologo /O2 /MT /W3 /EHsc /std:c++17 /D_CRT_SECURE_NO_WARNINGS /D_WINSOCK_DEPRECATED_NO_WARNINGS ..\src\test.cpp ..\src\net.cpp ..\src\pose.cpp /Fe:"..\out\test.exe" /link user32.lib ws2_32.lib ole32.lib oleaut32.lib uuid.lib bcrypt.lib || exit /b 1
echo built
