@echo off
rem Build out\build\e2_d3d11_driver_mfc.dll (x86, MSVC). Usage: tools\build_driver.bat
rem Needs out\lib\e2mfc.lib (python tools\make_import_lib.py "<game dir>" e2mfc.dll).
setlocal
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath`) do set "VS=%%I"
if not defined VS (echo MSVC not found & exit /b 1)
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set "ROOT=%~dp0.."
set "OUT=%ROOT%\out\build\driver"
if not exist "%OUT%" mkdir "%OUT%"
rem Dear ImGui (third_party\imgui, MIT): the photo mode's effects panel
set "IMG=%ROOT%\third_party\imgui"
cl /nologo /std:c++17 /O2 /MT /DNDEBUG /EHsc /W3 /wd4996 /LD /I "%ROOT%\include" /I "%IMG%" /Fo"%OUT%\\" ^
   "%ROOT%\src\e2_d3d11_driver\driver.cpp" ^
   "%IMG%\imgui.cpp" "%IMG%\imgui_draw.cpp" "%IMG%\imgui_tables.cpp" "%IMG%\imgui_widgets.cpp" ^
   "%IMG%\backends\imgui_impl_dx11.cpp" ^
   /link /NOLOGO /MACHINE:X86 /OUT:"%OUT%\e2_d3d11_driver_mfc.dll" "%ROOT%\out\lib\e2mfc.lib" user32.lib ole32.lib windowscodecs.lib dinput8.lib dxguid.lib gdi32.lib d3dcompiler.lib
exit /b %ERRORLEVEL%
