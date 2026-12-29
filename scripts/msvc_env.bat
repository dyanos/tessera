@echo off
if /i "%VSCMD_ARG_TGT_ARCH%"=="%~1" goto ready
set "TESSERA_VS_ROOT=%VSINSTALLDIR%"
if not defined TESSERA_VS_ROOT (
    for /f "usebackq tokens=*" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "TESSERA_VS_ROOT=%%i"
)
if not exist "%TESSERA_VS_ROOT%\VC\Auxiliary\Build\vcvarsall.bat" (
    echo Visual Studio C++ build tools were not found. 1>&2
    exit /b 1
)
call "%TESSERA_VS_ROOT%\VC\Auxiliary\Build\vcvarsall.bat" %~1 >nul
if errorlevel 1 exit /b 1
:ready
chcp 65001 >nul
exit /b 0
