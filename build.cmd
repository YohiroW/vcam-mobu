@echo off
setlocal EnableExtensions DisableDelayedExpansion

echo Preparing the Visual Studio x64 build environment...
where pwsh.exe >nul 2>&1
if errorlevel 1 (
    echo PowerShell 7.2 or later ^(pwsh.exe^) is required. 1>&2
    goto failed
)

if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto build
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
set "VS_ROOT="
if exist "%VSWHERE%" (
    for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS_ROOT=%%I"
)
if not defined VS_ROOT (
    echo Install Visual Studio or Build Tools with the MSVC x64 C++ workload. 1>&2
    goto failed
)

call "%VS_ROOT%\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 goto failed

:build
rem Keep CMake's MSVC include detection and Ninja on the same UTF-8 code page.
set "BUILD_CODE_PAGE="
for /f "tokens=2 delims=:" %%I in ('chcp.com') do set "BUILD_CODE_PAGE=%%I"
if defined BUILD_CODE_PAGE chcp.com 65001 >nul
pwsh.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0scripts\build.ps1" %*
set "BUILD_EXIT=%ERRORLEVEL%"
if defined BUILD_CODE_PAGE chcp.com %BUILD_CODE_PAGE% >nul
goto finish

:failed
set "BUILD_EXIT=1"

:finish
if not "%BUILD_EXIT%"=="0" (
    echo.
    echo ============================================================
    echo Build FAILED ^(exit code %BUILD_EXIT%^). Check the log above for details.
    echo ============================================================
)
if "%~1"=="" pause
exit /b %BUILD_EXIT%
