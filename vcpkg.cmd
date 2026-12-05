@echo off
rem Wrapper that runs vcpkg.exe with reproducible VS-bundled tools in PATH.

call "%~dp0scripts\ensure_vcpkg.bat" || exit /b 1

call "%~dp0vsenv.bat" || exit /b 1

rem Kagi's GCS binary cache needs a @kagi.com account; everyone else uses
rem vcpkg's local cache (%LOCALAPPDATA%\vcpkg\archives).
if not defined VCPKG_BINARY_SOURCES (
    if "%ORION_USE_KAGI_GCS%"=="1" (
        set "VCPKG_BINARY_SOURCES=clear;x-gcs,gs://kagi-orion-windows-artifacts/,readwrite"
    ) else (
        set "VCPKG_BINARY_SOURCES=clear;default,readwrite"
    )
)

set VCPKG_FORCE_DOWNLOADED_BINARIES=1

rem install: drop each port's build directories once it built (logs stay);
rem WebKit's alone take tens of GB.
set "ORION_VCPKG_INSTALL_OPTIONS="
if /i "%~1"=="install" set "ORION_VCPKG_INSTALL_OPTIONS=--clean-buildtrees-after-build --clean-packages-after-build"

"%~dp0external\vcpkg\vcpkg.exe" %* --z-tool-data-file="%~dp0vcpkg-tools.json" %ORION_VCPKG_INSTALL_OPTIONS%
exit /b %errorlevel%
