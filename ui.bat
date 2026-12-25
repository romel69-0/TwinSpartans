@echo off
setlocal
rem builds only the launcher window: GoW-ModLoader.exe (or the path given)
set EXE=%~1
if "%EXE%"=="" set EXE=%~dp0GoW-ModLoader.exe
set FW=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319
"%FW%\csc.exe" /nologo /target:winexe /platform:x64 /optimize+ /out:"%EXE%" /win32icon:"%~dp0src\loader\loader.ico" /res:"%~dp0src\loader\window.xaml",window.xaml /res:"%~dp0src\loader\page.xaml",page.xaml /r:System.IO.Compression.dll /r:System.Xaml.dll /r:"%FW%\WPF\PresentationFramework.dll" /r:"%FW%\WPF\PresentationCore.dll" /r:"%FW%\WPF\WindowsBase.dll" "%~dp0src\GoWModLoader.cs" || exit /b 1
if not "%~1"=="" exit /b 0
copy /y "%~dp0src\loader\title.ttf" "%~dp0GoW-ModLoader.ttf" >nul
exit /b 0
