@echo off
setlocal
if not defined CE8_VCVARS set "CE8_VCVARS=F:\VS2022\vcvars64.bat"
call "%CE8_VCVARS%" || exit /b 1
pushd "%~dp0" || exit /b 1
if not exist "..\build\setup" mkdir "..\build\setup" || exit /b 1
for %%D in ("..\build\setup") do set "OUT=%%~fD"
set "TEMP=%OUT%"
set "TMP=%OUT%"
set "TMPDIR=%OUT%"
rc /nologo /c65001 /fo "%OUT%\setup.res" setup.rc || exit /b 1
set "FLAGS=/nologo /MT /O2 /W4 /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWINVER=0x0601 /D_WIN32_WINNT=0x0601"
set "LIBS=user32.lib gdi32.lib gdiplus.lib shell32.lib ole32.lib comctl32.lib uuid.lib bcrypt.lib"
set "STUB=CE8SetupPreview"
set "TEST=setup_test"
if /i "%1"=="regression" (
  set "FLAGS=%FLAGS% /DCE8_CEF_TEST"
  set "STUB=CE8RegressionStub"
  set "TEST=setup_regression_test"
)
cl %FLAGS% wizard.cc "%OUT%\setup.res" /Fo"%OUT%\%STUB%.obj" /Fe:"%OUT%\%STUB%.exe" /link /SUBSYSTEM:WINDOWS,6.01 /MANIFEST:EMBED %LIBS% || exit /b 1
if not "%1"=="" (
  cl %FLAGS% ..\tests\setup_window.cc "%OUT%\setup.res" /Fo"%OUT%\%TEST%.obj" /Fe:"%OUT%\%TEST%.exe" /link /MANIFEST:EMBED %LIBS% || exit /b 1
)
popd
exit /b 0
