@echo off
setlocal
if not defined CE8_VCVARS set "CE8_VCVARS=F:\VS2022\vcvars64.bat"
call "%CE8_VCVARS%" || exit /b 1
if not defined CEF_DIR if exist "F:\cef\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64\Release\libcef.lib" set "CEF_DIR=F:\cef\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64"
if not defined CEF_DIR set "CEF_DIR=%~dp0..\..\cef\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64"
if not exist "%CEF_DIR%\libcef_dll\wrapper" (echo Set CEF_DIR to CEF 119 x64. & exit /b 1)
if not exist "%~dp0build\wr" mkdir "%~dp0build\wr" || exit /b 1
pushd "%~dp0build\wr" || exit /b 1
set "TEMP=%CD%"
set "TMP=%TEMP%"
set "TMPDIR=%TEMP%"
rem Explicitly exclude the macOS and Linux platform wrappers.
dir /b /s "%CEF_DIR%\libcef_dll\*.cc" | findstr /i /v /e /c:"_linux.cc" /c:"_mac.cc" /c:"_posix.cc" > "..\wr_names.txt"
(for /f "usebackq delims=" %%F in ("..\wr_names.txt") do echo "%%F") > "..\wr_files.txt"
cl /nologo /c /MP2 /EHsc /MD /O2 /std:c++17 /DNDEBUG /DWIN32 /D_WINDOWS /DNOMINMAX /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 /DWRAPPING_CEF_SHARED /I"%CEF_DIR%" /I"%CEF_DIR%\include" @"..\wr_files.txt"
set "RESULT=%ERRORLEVEL%"
popd
exit /b %RESULT%
