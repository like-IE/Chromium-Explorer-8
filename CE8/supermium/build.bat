@echo off
setlocal
if not defined CE8_DOWNLOADS set "CE8_DOWNLOADS=%~dp0..\..\..\downloads"
for %%D in ("%CE8_DOWNLOADS%") do set "CE8_DOWNLOADS=%%~fD"
set "DEPOT=%CE8_DOWNLOADS%\supermium\depot_tools"
if not exist "%DEPOT%\python3_bin_reldir.txt" (
  echo Bootstrap depot_tools in %DEPOT% first.
  exit /b 1
)
set /p PYDIR=<"%DEPOT%\python3_bin_reldir.txt"
set "TEMP=%CE8_DOWNLOADS%\toolcache"
set "TMP=%TEMP%"
set "TMPDIR=%TEMP%"
set "PYTHONHOME="
set "PYTHONPATH="
set "PYTHONDONTWRITEBYTECODE=1"
set "PYTHONNOUSERSITE=1"
set "PYTHONUTF8=1"
"%DEPOT%\%PYDIR%\python3.exe" -B "%~dp0build.py" %*
exit /b %ERRORLEVEL%
