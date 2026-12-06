@echo off
rem Build out\build\sndmfc\sndmfc.dll (x86, MSVC): compile, generate the .def from the object, link.
rem Usage: tools\build_sndmfc.bat
setlocal
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
set "OUT=%ROOT%\out\build\sndmfc"
if not exist "%OUT%" mkdir "%OUT%"
rem third_party\steamaudio\include: Steam Audio 4.8.1's headers (Apache 2.0) for the OPTIONAL binaural mode; its
rem phonon.dll is loaded at run time, so nothing of it is linked
cl /nologo /c /std:c++17 /O2 /MT /EHsc /W3 /wd4996 /GR /I"%ROOT%\third_party\steamaudio\include" ^
   /Fo"%OUT%\sndmfc.obj" "%ROOT%\src\sndmfc\sndmfc.cpp" || exit /b 1
python "%ROOT%\tools\make_sndmfc_def.py" "%OUT%\sndmfc.obj" "%OUT%\sndmfc.def" || exit /b 1
link /NOLOGO /DLL /MACHINE:X86 /OUT:"%OUT%\sndmfc.dll" /DEF:"%OUT%\sndmfc.def" "%OUT%\sndmfc.obj" user32.lib xaudio2.lib xapobase.lib ole32.lib || exit /b 1
exit /b 0
