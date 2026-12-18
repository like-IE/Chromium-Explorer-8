@echo off
rem CE8: compile the CEF C++ wrapper (all sources under CEF_DIR\libcef_dll) into build\wr\*.obj
rem Run once before build.bat. Usage: set CEF_DIR=... then run.
setlocal
if "%CEF_DIR%"=="" set CEF_DIR=%~dp0..\..\cef\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64
set REPO=%~dp0
call "F:\VS2015\VC\vcvarsall.bat" x64 >nul
set INCLUDE=%INCLUDE%;C:\Program Files (x86)\Windows Kits\10\Include\10.0.10150.0\ucrt
set LIB=%LIB%;C:\Program Files (x86)\Windows Kits\10\Lib\10.0.10150.0\ucrt\x64
if not exist "%REPO%build\wr" mkdir "%REPO%build\wr"
pushd "%REPO%build\wr"
where /q cl || (echo Error: cl.exe not in PATH ^(VS2015 vcvars failed^) & popd & exit /b 1)
dir /b /s "%CEF_DIR%\libcef_dll\*.cc" > "%REPO%build\wr_files.txt"
for /f "usebackq delims=" %%f in ("%REPO%build\wr_files.txt") do (
  cl /nologo /c /EHsc /MD /O2 /DNDEBUG /DWIN32 /D_WINDOWS /DNOMINMAX /FI"%REPO%src\nominmax.h" /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 /DWRAPPING_CEF_SHARED /I"%CEF_DIR%" /I"%CEF_DIR%\include" "%%f" || (popd & exit /b 1)
)
popd
echo Wrapper objects done.
