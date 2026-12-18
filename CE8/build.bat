@echo off
rem CE8 (Chromium Explorer 8) build script
rem Toolchain: VS2015 x64 + Windows 8.1 SDK + UCRT (from Windows 10 SDK 10150) + CEF 119.4.7 prebuilt package
rem Usage: set CEF_DIR=<path to cef_binary_119.4.7_..._windows64> then run from the CE8 folder.
setlocal
if "%CEF_DIR%"=="" set CEF_DIR=%~dp0..\..\cef\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64
set REPO=%~dp0
call "F:\VS2015\VC\vcvarsall.bat" x64 >nul
if not exist "%CEF_DIR%\Release\libcef.lib" (echo CEF package not found: %CEF_DIR% & exit /b 1)
set INCLUDE=%INCLUDE%;C:\Program Files (x86)\Windows Kits\10\Include\10.0.10150.0\ucrt
set LIB=%LIB%;C:\Program Files (x86)\Windows Kits\10\Lib\10.0.10150.0\ucrt\x64
if not exist "%REPO%build\icons" mkdir "%REPO%build\icons"
copy /y "%REPO%icons\*.png" "%REPO%build\icons\" >nul
pushd "%REPO%build"
cl /nologo /EHsc /MD /O2 /DNDEBUG /DWIN32 /D_WINDOWS /DUNICODE /D_UNICODE /DNOMINMAX /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 /I"%CEF_DIR%" /I"%CEF_DIR%\include" /I"%REPO%src" "%REPO%src\main.cpp" "%REPO%src\shell.cpp" /Fe"cexplore.exe" /link /SUBSYSTEM:WINDOWS "%CEF_DIR%\Release\libcef.lib" "%REPO%build\wr\*.obj" user32.lib gdi32.lib shell32.lib comctl32.lib ole32.lib advapi32.lib uxtheme.lib gdiplus.lib
if errorlevel 1 (popd & exit /b 1)
copy /y "%CEF_DIR%\Release\*.dll" "%REPO%build\" >nul
copy /y "%CEF_DIR%\Release\*.bin" "%REPO%build\" >nul
copy /y "%CEF_DIR%\Release\*.json" "%REPO%build\" >nul
copy /y "%CEF_DIR%\Resources\*.pak" "%REPO%build\" >nul
copy /y "%CEF_DIR%\Resources\*.dat" "%REPO%build\" >nul
if not exist "%REPO%build\locales" xcopy /e /i /y "%CEF_DIR%\Resources\locales" "%REPO%build\locales" >nul
popd
echo Done: %REPO%build\cexplore.exe
