@echo off
setlocal
cd /d %~dp0

:: Builds installer\Output\Cassini-Setup-<version>.exe from the Release build
:: (ci\build_release.cmd) with Inno Setup; see installer\orion.iss.

set /p VERSION=<VERSION
set "SRC=%~dp0Orion\bin\x64\Release\net10.0-windows10.0.26100.0\win-x64"
if not exist "%SRC%\Cassini.exe" (
    echo ERROR: no Release build. Run ci\build_release.cmd first.
    exit /b 1
)

:: Inno Setup compiler
set "ISCC="
for %%P in (
    "%ProgramFiles(x86)%\Inno Setup 6\ISCC.exe"
    "%ProgramFiles%\Inno Setup 6\ISCC.exe"
    "%LOCALAPPDATA%\Programs\Inno Setup 6\ISCC.exe"
    "%ProgramFiles(x86)%\Inno Setup 7\ISCC.exe"
    "%ProgramFiles%\Inno Setup 7\ISCC.exe"
    "%LOCALAPPDATA%\Programs\Inno Setup 7\ISCC.exe"
) do if not defined ISCC if exist %%P set "ISCC=%%~P"
if not defined ISCC for /f "delims=" %%P in ('where ISCC.exe 2^>nul') do if not defined ISCC set "ISCC=%%P"
if not defined ISCC (
    echo ERROR: Inno Setup is not installed. Install it with:
    echo   winget install --id JRSoftware.InnoSetup -e
    exit /b 1
)

:: MSVC runtime DLLs to ship with the app (vcvars sets VCToolsRedistDir)
call "%~dp0vsenv.bat" >nul || (echo ERROR: vsenv.bat failed & exit /b 1)
set "CRT="
for /d %%D in ("%VCToolsRedistDir%x64\Microsoft.VC*.CRT") do set "CRT=%%~fD"
if not defined CRT (
    echo ERROR: MSVC runtime DLLs not found under "%VCToolsRedistDir%x64"
    exit /b 1
)

echo Packaging %SRC%
echo MSVC runtime: %CRT%
"%ISCC%" /Qp "/DAppVersion=%VERSION%" "/DSourceDir=%SRC%" "/DCrtDir=%CRT%" installer\orion.iss || (echo ERROR: Inno Setup failed & exit /b 1)

echo.
echo SUCCESS: installer\Output\Cassini-Setup-%VERSION%.exe
