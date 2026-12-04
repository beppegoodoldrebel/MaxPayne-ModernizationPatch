@echo off
rem Build out\build\adpcm_check\adpcm_check.exe (x86): our ADPCM decoder against Windows ACM.
setlocal
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
set "OUT=%ROOT%\out\build\adpcm_check"
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++17 /O2 /EHsc /W3 /wd4996 /Fo"%OUT%\\" /Fe"%OUT%\adpcm_check.exe" "%ROOT%\tools\adpcm_check.cpp" msacm32.lib || exit /b 1
exit /b 0
