@echo off
rem Local bridge for the x64-only toolchain. Chromium probes x86 even for x64.
rem Placed in the extracted x86 target's VC directory by build.py.
if not defined CE8_VCVARS exit /b 1
if not "%~2"=="10.0.26100.0" exit /b 1
call "%CE8_VCVARS%" || exit /b 1
set "TEMP=%CE8_TEMP%"
set "TMP=%TEMP%"
set "TMPDIR=%TEMP%"
if /I "%~1"=="amd64" exit /b 0
if /I not "%~1"=="amd64_x86" exit /b 1
set "CE8_X86_VC=%~dp0Tools\MSVC\%VCToolsVersion%"
set "CE8_X86_SDK=%~dp0..\Windows Kits\10\Lib\%WindowsSDKVersion%"
if not exist "%CE8_X86_VC%\bin\Hostx64\x86\cl.exe" exit /b 1
set "VSCMD_ARG_TGT_ARCH=x86"
set "PATH=%CE8_X86_VC%\bin\Hostx64\x86;%PATH%"
set "LIB=%CE8_X86_VC%\lib\x86;%CE8_X86_VC%\atlmfc\lib\x86;%CE8_X86_SDK%ucrt\x86;%CE8_X86_SDK%um\x86"
set "LIBPATH=%LIB%"
exit /b 0
