@echo off
cd %~dp0
REM Non-recursive: orion-gtk's nested submodules (zlib, libuv, libzip, sqlite,
REM pugixml, reflectcpp, etc.) are not needed on Windows — those dependencies
REM are provided by vcpkg via ORION_USE_SYSTEM_DEPS=ON.
git submodule update --init

REM The public archive lists both submodules in .gitmodules but pins no commit
REM for either, so the command above checks out nothing. Clone them directly.
REM orion-linux 3f041d9 ("Public release") is the commit published with this
REM archive.
if not exist "%~dp0external\orion-gtk\.git" (
    echo Cloning orion-linux into external\orion-gtk...
    git clone https://github.com/kagisearch/orion-linux "%~dp0external\orion-gtk" || exit /b 1
    git -C "%~dp0external\orion-gtk" checkout --quiet 3f041d9 || exit /b 1
)
REM vcpkg needs full history to resolve the baseline in vcpkg-configuration.json.
if not exist "%~dp0external\vcpkg\.git" (
    echo Cloning vcpkg into external\vcpkg...
    git clone https://github.com/microsoft/vcpkg "%~dp0external\vcpkg" || exit /b 1
    git -C "%~dp0external\vcpkg" checkout --quiet 071f676f662b8d36a2f1762c63516e60b99d375b || exit /b 1
)

REM The core module is configured against vcpkg's packages. On a fresh
REM checkout they are not installed yet: run vcpkg.cmd install first, then
REM update_core_module.bat.
if not exist "%~dp0vcpkg_installed\x64-windows" (
    echo.
    echo Next: cef.py.cmd switch official stable, scripts\fetch_webkit_src.py.cmd,
    echo vcpkg.cmd install, update_core_module.bat. See README.
    exit /b 0
)
call "%~dp0noenv_update_core_module.bat" || exit /b
