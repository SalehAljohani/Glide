@echo off
rem Builds the drawing-engine prototype: prototype\Glide.exe (see dock.cpp). Same toolchain as ..\build.cmd.
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d "%~dp0"
if not exist obj mkdir obj
set "WINRT=%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt"
cl /nologo /std:c++17 /EHsc /O1 /MT /W3 /DNDEBUG /I "%WINRT%" /Fo:obj\ /Fe:Glide.exe dock.cpp /link /SUBSYSTEM:WINDOWS /OPT:REF /OPT:ICF
exit /b %errorlevel%
