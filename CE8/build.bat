@echo off
setlocal
set "ROOT=%~dp0"
if not defined CE8_VCVARS set "CE8_VCVARS=F:\VS2022\vcvars64.bat"
if not defined CEF_DIR if exist "F:\cef\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64\Release\libcef.lib" set "CEF_DIR=F:\cef\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64"
if not defined CEF_DIR set "CEF_DIR=%ROOT%..\..\cef\cef_binary_119.4.7+g55e15c8+chromium-119.0.6045.199_windows64"
call "%CE8_VCVARS%" || exit /b 1
if not exist "%ROOT%build\temp" mkdir "%ROOT%build\temp" || exit /b 1
pushd "%ROOT%build" || exit /b 1
set "TEMP=%CD%\temp"
set "TMP=%TEMP%"
set "TMPDIR=%TEMP%"
set "FLAGS=/nologo /EHsc /O2 /std:c++17 /utf-8 /DNDEBUG /DWIN32 /D_WINDOWS /DUNICODE /D_UNICODE /DNOMINMAX /DWINVER=0x0601 /D_WIN32_WINNT=0x0601"
if exist "%ROOT%icons\*.png" (
  if not exist icons mkdir icons
  copy /y "%ROOT%icons\*.png" icons\ >nul || goto fail
)
cl %FLAGS% /MT "%ROOT%src\main.cpp" "%ROOT%src\shell.cpp" "%ROOT%src\aero.cpp" "%ROOT%src\commands.cpp" /Fe:cexplore.exe /link /MANIFEST:EMBED /SUBSYSTEM:WINDOWS,6.01 user32.lib gdi32.lib shell32.lib comctl32.lib ole32.lib advapi32.lib || goto fail
if /i "%~1"=="shell" goto done
if not exist "wr\*.obj" (echo Build the CEF wrapper first. & goto fail)
cl %FLAGS% /MD /LD /DWRAPPING_CEF_SHARED /I"%CEF_DIR%" /I"%CEF_DIR%\include" "%ROOT%src\cef_engine.cpp" /Fe:ce8_engine.dll /link /MANIFEST:EMBED "%CEF_DIR%\Release\libcef.lib" wr\*.obj user32.lib gdi32.lib shell32.lib comctl32.lib ole32.lib advapi32.lib || goto fail
for %%X in (dll bin json) do if exist "%CEF_DIR%\Release\*.%%X" copy /y "%CEF_DIR%\Release\*.%%X" . >nul || goto fail
for %%X in (pak dat) do copy /y "%CEF_DIR%\Resources\*.%%X" . >nul || goto fail
xcopy /e /i /y /q "%CEF_DIR%\Resources\locales" locales >nul || goto fail
:done
echo Built %CD%\cexplore.exe
popd
exit /b 0
:fail
popd
exit /b 1
