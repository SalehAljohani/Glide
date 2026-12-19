@echo off
rem Builds Glide.exe with the Visual Studio 2022 Build Tools (x64, static CRT, size-optimised).
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d "%~dp0"
if not exist obj mkdir obj
if not exist src\glide.ico powershell -NoProfile -ExecutionPolicy Bypass -File src\make-icon.ps1 || exit /b 1
rc /nologo /i src /fo obj\glide.res src\glide.rc || exit /b 1
rem C++/WinRT headers (for the Bluetooth / Wi-Fi radio switches) ship with the Windows SDK but are not on the default include path
set "WINRT=%WindowsSdkDir%Include\%WindowsSDKVersion%cppwinrt"
cl /nologo /std:c++17 /EHsc /O1 /MT /W3 /DNDEBUG /I "%WINRT%" /Fo:obj\ /Fe:Glide.exe src\glide.cpp src\system.cpp src\tray.cpp obj\glide.res ^
   /link /SUBSYSTEM:WINDOWS /MANIFEST:EMBED /MANIFESTINPUT:src\glide.manifest /OPT:REF /OPT:ICF
exit /b %errorlevel%
