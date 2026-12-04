@echo off
rem Build out\build\launcher\MaxPayneLauncher.exe (x86, MSVC). Usage: tools\build_launcher.bat
rem Copy it into the game's folder (next to MaxPayne.exe).
setlocal
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
set "OUT=%ROOT%\out\build\launcher"
set "IMG=%ROOT%\third_party\imgui"
if not exist "%OUT%" mkdir "%OUT%"
rem The game's icon for the launcher's file: taken from the player's own MaxPayne.exe at build time (never part of the
rem sources). MAXPAYNE_EXE overrides the path; no game there = a launcher without the icon.
if not defined MAXPAYNE_DIR set "MAXPAYNE_DIR=%ProgramFiles(x86)%\Steam\steamapps\common\Max Payne"
if not defined MAXPAYNE_EXE set "MAXPAYNE_EXE=%MAXPAYNE_DIR%\MaxPayne.exe"
set "RES="
if exist "%OUT%\launcher.res" del "%OUT%\launcher.res"
python -I "%ROOT%\tools\extract_exe_icon.py" "%MAXPAYNE_EXE%" "%OUT%\maxpayne.ico" && (
  > "%OUT%\launcher.rc" echo 1 ICON "maxpayne.ico"
  rc /nologo /fo "%OUT%\launcher.res" "%OUT%\launcher.rc" && set "RES=%OUT%\launcher.res"
)
cl /nologo /std:c++17 /O2 /MT /DNDEBUG /EHsc /W3 /wd4996 /I "%IMG%" /Fo"%OUT%\\" /Fe"%OUT%\MaxPayneLauncher.exe" ^
   "%ROOT%\src\launcher\launcher.cpp" ^
   "%IMG%\imgui.cpp" "%IMG%\imgui_draw.cpp" "%IMG%\imgui_tables.cpp" "%IMG%\imgui_widgets.cpp" ^
   "%IMG%\backends\imgui_impl_dx11.cpp" "%IMG%\backends\imgui_impl_win32.cpp" ^
   /link /NOLOGO /SUBSYSTEM:WINDOWS user32.lib gdi32.lib shell32.lib d3d11.lib d3dcompiler.lib dwmapi.lib advapi32.lib %RES%
exit /b %ERRORLEVEL%
