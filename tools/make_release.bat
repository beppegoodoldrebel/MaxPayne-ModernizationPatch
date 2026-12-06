@echo off
rem Build everything and assemble the release: out\release\ (to copy into the game's folder as it is) and
rem out\MaxPayneModern.zip. Usage: tools\make_release.bat
rem MAXPAYNE_DIR = the game's folder (default below): only read, for e2mfc.dll's import library and rlmfc.dll.
setlocal
set "ROOT=%~dp0.."
if not defined MAXPAYNE_DIR set "MAXPAYNE_DIR=%ProgramFiles(x86)%\Steam\steamapps\common\Max Payne"
set "REL=%ROOT%\out\release"

if not exist "%ROOT%\out\lib\e2mfc.lib" (
  python "%ROOT%\tools\make_import_lib.py" "%MAXPAYNE_DIR%" e2mfc.dll || (echo set MAXPAYNE_DIR to the game's folder & exit /b 1)
)
rem stale outputs must not slip into the release if a build fails
del /q "%ROOT%\out\build\driver\e2_d3d11_driver_mfc.dll" "%ROOT%\out\build\sndmfc\sndmfc.dll" ^
       "%ROOT%\out\build\launcher\MaxPayneLauncher.exe" 2>nul
call "%ROOT%\tools\build_driver.bat" || exit /b 1
call "%ROOT%\tools\build_sndmfc.bat" || exit /b 1
rem the public launcher carries no Remedy icon: it shows the one of the player's MaxPayne.exe at run time
set "MAXPAYNE_EXE=%ROOT%\out\no-icon"
call "%ROOT%\tools\build_launcher.bat" || exit /b 1

if exist "%REL%" rmdir /s /q "%REL%"
mkdir "%REL%\e2driver\luts" || exit /b 1
copy /y "%ROOT%\out\build\launcher\MaxPayneLauncher.exe" "%REL%\" >nul || exit /b 1
copy /y "%ROOT%\out\build\sndmfc\sndmfc.dll" "%REL%\" >nul || exit /b 1
copy /y "%ROOT%\dist\sndmfc.ini" "%REL%\" >nul || exit /b 1
rem Steam Audio (Valve, Apache 2.0) for the OPTIONAL headphone mode: phonon.dll from the SDK (steamaudio_4.8.1.zip,
rem github.com/ValveSoftware/steam-audio/releases) extracted in out\steamaudio\sdk, or STEAMAUDIO_DIR
if not defined STEAMAUDIO_DIR set "STEAMAUDIO_DIR=%ROOT%\out\steamaudio\sdk\steamaudio"
copy /y "%STEAMAUDIO_DIR%\lib\windows-x86\phonon.dll" "%REL%\" >nul || (echo Steam Audio SDK not found: STEAMAUDIO_DIR & exit /b 1)
copy /y "%STEAMAUDIO_DIR%\THIRDPARTY.md" "%REL%\phonon_THIRDPARTY.md" >nul || exit /b 1
copy /y "%ROOT%\third_party\steamaudio\NOTICE.txt" "%REL%\phonon_NOTICE.txt" >nul || exit /b 1
copy /y "%ROOT%\third_party\steamaudio\LICENSE.txt" "%REL%\phonon_LICENSE.txt" >nul || exit /b 1
rem rlmfc.dll with the CPU-check fix, made from the game's own copy (never kept in the repository)
python -I "%ROOT%\tools\patch_rlmfc.py" "%MAXPAYNE_DIR%\rlmfc.dll" "%REL%\rlmfc.dll" || exit /b 1
copy /y "%ROOT%\out\build\driver\e2_d3d11_driver_mfc.dll" "%REL%\e2driver\" >nul || exit /b 1
copy /y "%ROOT%\dist\e2driver\e2_d3d11.ini" "%REL%\e2driver\" >nul || exit /b 1
python -I "%ROOT%\tools\make_luts.py" "%REL%\e2driver\luts" >nul || exit /b 1
copy /y "%ROOT%\dist\INSTALL.txt" "%REL%\MaxPayneModern_INSTALL.txt" >nul || exit /b 1
copy /y "%ROOT%\third_party\imgui\LICENSE.txt" "%REL%\e2driver\imgui_LICENSE.txt" >nul || exit /b 1
if exist "%ROOT%\LICENSE" copy /y "%ROOT%\LICENSE" "%REL%\MaxPayneModern_LICENSE.txt" >nul

if exist "%ROOT%\out\MaxPayneModern.zip" del "%ROOT%\out\MaxPayneModern.zip"
powershell -NoProfile -Command "Compress-Archive -Path '%REL%\*' -DestinationPath '%ROOT%\out\MaxPayneModern.zip'" || exit /b 1
echo Release: %REL%  and  out\MaxPayneModern.zip
exit /b 0
