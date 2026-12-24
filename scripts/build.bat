@echo off
setlocal enabledelayedexpansion

set "ROOT=%~dp0.."
for %%I in ("%ROOT%") do set "ROOT=%%~fI"
set "DIST=%ROOT%\dist"

echo ========================================================
echo   Smart7zLauncher Build Script
echo ========================================================
echo Root: %ROOT%
echo Dist: %DIST%
echo.

if not exist "%DIST%" mkdir "%DIST%"

echo [1/2] Building Smart7zLauncher.exe (.NET Framework 4.8)...
dotnet build "%ROOT%\src\Launcher\Smart7zLauncher.csproj" -c Release -o "%ROOT%\src\Launcher\bin\Release\net48"
if errorlevel 1 (
    echo [ERROR] Failed to build Smart7zLauncher.exe
    exit /b 1
)
copy /y "%ROOT%\src\Launcher\bin\Release\net48\Smart7zLauncher.exe" "%DIST%\Smart7zLauncher.exe" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy Smart7zLauncher.exe to dist
    exit /b 1
)

echo.
echo [2/2] Publishing Smart7zShellExt.dll (.NET 8 Native AOT win-x64)...
dotnet publish "%ROOT%\src\ShellExt\Smart7zShellExt.csproj" -c Release -r win-x64 -o "%ROOT%\src\ShellExt\bin\Release\net8.0-windows\win-x64\publish"
if errorlevel 1 (
    echo [ERROR] Failed to publish Smart7zShellExt.dll
    exit /b 1
)
copy /y "%ROOT%\src\ShellExt\bin\Release\net8.0-windows\win-x64\publish\Smart7zShellExt.dll" "%DIST%\Smart7zShellExt.dll" >nul
if errorlevel 1 (
    echo [ERROR] Failed to copy Smart7zShellExt.dll to dist
    exit /b 1
)

echo.
echo ========================================================
echo   Build Succeeded! Output files in dist\:
echo ========================================================
dir "%DIST%\Smart7zLauncher.exe" "%DIST%\Smart7zShellExt.dll"
exit /b 0
