@echo off
rem Decompile chosen MaxPayne.exe functions into out\ghidra_exe\ADDRESS.c (imports and analyses the exe the first time).
rem Usage: tools\ghidra_decompile_exe.bat ADDRESS [ADDRESS ...]   (hex, no 0x)
setlocal
set "ROOT=%~dp0.."
if not defined MAXPAYNE_DIR set "MAXPAYNE_DIR=%ProgramFiles(x86)%\Steam\steamapps\common\Max Payne"
set "EXE=%MAXPAYNE_DIR%\MaxPayne.exe"
set "OUT=%ROOT%\out\ghidra_exe"
set "MARK=%ROOT%\ghidra\MaxPayne.rep\idata\MaxPayne.exe.imported"
if exist "%MARK%" goto process
call "%~dp0ghidra_headless.bat" -import "%EXE%" -scriptPath "%~dp0ghidra_scripts" -postScript DecompileFunctions.java "%OUT%" %*
rem the headless analyser may exit non-zero after a successful import: the marker is written anyway
echo.> "%MARK%"
goto :eof
:process
call "%~dp0ghidra_headless.bat" -process maxpayne.exe -noanalysis -scriptPath "%~dp0ghidra_scripts" -postScript DecompileFunctions.java "%OUT%" %*
