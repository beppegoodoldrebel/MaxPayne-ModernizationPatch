@echo off
rem Steam Audio HRTF check (tools\hrtf_check.cpp), x86 like sndmfc.dll. Needs the Steam Audio SDK extracted in
rem out\steamaudio\sdk (steamaudio_4.8.1.zip from github.com/ValveSoftware/steam-audio/releases).
setlocal
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
set "SA=%ROOT%\out\steamaudio\sdk\steamaudio"
set "OUT=%ROOT%\out\build\hrtf_check"
if not exist "%SA%\include\phonon.h" (echo Steam Audio SDK not found in %SA% & exit /b 1)
if not exist "%OUT%" mkdir "%OUT%"
cl /nologo /std:c++17 /O2 /EHsc /W3 /wd4996 /I"%SA%\include" /Fo"%OUT%\\" /Fe"%OUT%\hrtf_check.exe" "%ROOT%\tools\hrtf_check.cpp" ^
   "%SA%\lib\windows-x86\phonon.lib" || exit /b 1
copy /y "%SA%\lib\windows-x86\phonon.dll" "%OUT%\" >nul
exit /b 0
