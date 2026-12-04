@echo off
rem Compile src/layout_check (x86, MSVC) to check the draft e2mfc header. Usage: tools\build_layout_check.bat
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
if not exist "%ROOT%\out\build" mkdir "%ROOT%\out\build"
cl /nologo /std:c++17 /W3 /EHsc /I "%ROOT%\include" /Fo"%ROOT%\out\build\\" /Fe"%ROOT%\out\build\layout_check.exe" "%ROOT%\src\layout_check\layout_check.cpp"
exit /b %ERRORLEVEL%
