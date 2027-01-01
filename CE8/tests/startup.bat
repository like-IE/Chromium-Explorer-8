@echo off
setlocal
if not defined CE8_VCVARS set "CE8_VCVARS=F:\VS2022\vcvars64.bat"
call "%CE8_VCVARS%" || exit /b 1
set "ROOT=%~dp0.."
if not exist "%ROOT%\build\tests" mkdir "%ROOT%\build\tests" || exit /b 1
pushd "%ROOT%\build\tests" || exit /b 1
set "TEMP=%CD%"
set "TMP=%CD%"
set "TMPDIR=%CD%"
cl /nologo /MT /EHsc /std:c++17 /utf-8 /W4 "%~dp0sandbox_startup.cpp" /Fe:sandbox_startup.exe && sandbox_startup.exe
if errorlevel 1 exit /b 1
cl /nologo /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 /I"%ROOT%\src" "%~dp0startup.cpp" "%ROOT%\src\shell.cpp" "%ROOT%\src\aero.cpp" "%ROOT%\src\commands.cpp" /Fe:startup.exe /link /MANIFEST:EMBED user32.lib gdi32.lib shell32.lib comctl32.lib ole32.lib advapi32.lib && startup.exe
set "RESULT=%ERRORLEVEL%"
popd
exit /b %RESULT%
