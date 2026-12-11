@echo off
setlocal
set ROOT=%~dp0
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set VS=%%i
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" >nul 2>nul || exit /b 1
cl /nologo /utf-8 /std:c++20 /EHsc /O1 /DUNICODE /D_UNICODE "%ROOT%tests\stresswin.cpp" /Fe"%ROOT%bin\stresswin.exe" /link /SUBSYSTEM:WINDOWS user32.lib gdi32.lib
