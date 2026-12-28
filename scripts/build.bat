@echo off
setlocal enabledelayedexpansion

set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "DIST=%ROOT%\dist"

echo ========================================================
echo   Smart7zLauncher Pure C++20 Build Script
echo ========================================================
echo Root: %ROOT%
echo Dist: %DIST%
echo.

if not exist "%DIST%" mkdir "%DIST%"

echo [1/3] Building smart7z_core.lib (C++20 static /MT)...
powershell -ExecutionPolicy Bypass -File "%ROOT%\scripts\build_cpp_core.ps1" -SkipTests
if errorlevel 1 (
    echo [ERROR] Failed to build smart7z_core.lib
    exit /b 1
)

echo.
echo [2/3] Building Smart7zLauncher.exe (Pure C++20 Win32 win-x64, static /MT)...
powershell -ExecutionPolicy Bypass -File "%ROOT%\scripts\build_cpp_launcher.ps1" -SkipCoreBuild
if errorlevel 1 (
    echo [ERROR] Failed to build Smart7zLauncher.exe
    exit /b 1
)

echo.
echo [3/3] Building Smart7zShellExt.dll (Pure C++20 COM win-x64, static /MT)...
powershell -ExecutionPolicy Bypass -File "%ROOT%\scripts\build_cpp_shellext.ps1"
if errorlevel 1 (
    echo [ERROR] Failed to build Smart7zShellExt.dll
    exit /b 1
)

echo.
echo ========================================================
echo   Build Succeeded! Output files in dist\:
echo ========================================================
dir "%DIST%\Smart7zLauncher.exe" "%DIST%\Smart7zShellExt.dll"
exit /b 0
