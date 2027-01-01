@echo off
rem Builds Glide.exe and GlideGuard.exe with Visual Studio 2022 C++ tools (x64, static CRT, size-optimised).
setlocal
rem Find any VS install with the C++ tools: Build Tools on a dev PC, Enterprise on GitHub's runners
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d "%~dp0"
if not exist obj mkdir obj
if not exist src\glide.ico powershell -NoProfile -ExecutionPolicy Bypass -File src\make-icon.ps1 || exit /b 1
rc /nologo /i src /fo obj\glide.res src\glide.rc || exit /b 1
rem C++/WinRT headers (for the Bluetooth / Wi-Fi radio switches) ship with the Windows SDK but are not on the default include path
set "WINRT=%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt"
cl /nologo /std:c++17 /EHsc /O1 /MT /W3 /DNDEBUG /I "%WINRT%" /Fo:obj\ /Fe:Glide.exe src\glide.cpp src\system.cpp src\tray.cpp obj\glide.res ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTINPUT:src\glide.manifest /OPT:REF /OPT:ICF || exit /b 1
rem The guard that gives the taskbar back if Glide is killed (src\guard.cpp)
rc /nologo /fo obj\guard.res src\guard.rc || exit /b 1
cl /nologo /std:c++17 /EHsc /O1 /MT /W3 /DNDEBUG /Fo:obj\ /Fe:GlideGuard.exe src\guard.cpp obj\guard.res ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTINPUT:src\glide.manifest /OPT:REF /OPT:ICF
exit /b %errorlevel%
