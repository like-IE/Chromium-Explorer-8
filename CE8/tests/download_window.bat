@echo off
setlocal
if not defined CE8_ABDM exit /b 2
if not defined CE8_VCVARS set "CE8_VCVARS=F:\VS2022\vcvars64.bat"
call "%CE8_VCVARS%" || exit /b 1
set "SRC=%~dp0..\supermium"
pushd "%CE8_ABDM%" || exit /b 1
set "TEMP=%CD%"
set "TMP=%CD%"
set "TMPDIR=%CD%"
cl /nologo /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DWINVER=0x0601 /D_WIN32_WINNT=0x0601 /I"%SRC%" "%~dp0download_window.cc" "%SRC%\download_session.cc" "%SRC%\abdm_process.cc" "%SRC%\download_dialog.cc" /Fe:ce8_dl_test.exe /link /MANIFEST:EMBED user32.lib gdi32.lib shell32.lib comctl32.lib comdlg32.lib ole32.lib uuid.lib
set "RESULT=%ERRORLEVEL%"
popd
exit /b %RESULT%
