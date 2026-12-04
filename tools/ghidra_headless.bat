@echo off
rem Run Ghidra headless against the MaxPayneRE project (ghidra\MaxPayne).
rem Usage: ghidra_headless.bat [analyzeHeadless args...]
set "JAVA_HOME=C:\Program Files\Microsoft\jdk-25.0.5.21-hotspot"
set "PATH=%JAVA_HOME%\bin;%PATH%"
set "GHIDRA=%USERPROFILE%\Tools\ghidra_12.2_PUBLIC"
for %%I in ("%~dp0..\ghidra") do set "PROJ=%%~fI"
if not exist "%PROJ%" mkdir "%PROJ%"
rem Keep Ghidra settings/cache out of AppData (MSIX app: AppData writes are virtualized, Felix OSGi fails).
set "JAVA_TOOL_OPTIONS=-Dapplication.settingsdir=%USERPROFILE%\Tools\ghidra-settings -Dapplication.cachedir=%USERPROFILE%\Tools\ghidra-cache"
call "%GHIDRA%\support\analyzeHeadless.bat" "%PROJ%" MaxPayne %* < NUL
