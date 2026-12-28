param(
    [switch]$SkipCopyToDist
)

$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$SrcDir = Join-Path $Root "src\ShellExtCpp"
$BuildDir = Join-Path $SrcDir "build"
$DistDir = Join-Path $Root "dist"
$SrcFile = Join-Path $SrcDir "ShellExt.cpp"
$DefFile = Join-Path $SrcDir "Smart7zShellExt.def"
$OutDll = Join-Path $BuildDir "Smart7zShellExt.dll"
$DistDll = Join-Path $DistDir "Smart7zShellExt.dll"

function Find-VcVars64 {
    $candidates = @(
        "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat",
        "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    )
    foreach ($c in $candidates) {
        if (Test-Path $c) { return $c }
    }

    $vswhere = "C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $installPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
        if ($installPath) {
            $vc = Join-Path $installPath "VC\Auxiliary\Build\vcvars64.bat"
            if (Test-Path $vc) { return $vc }
        }
    }

    return $null
}

$vcVars = Find-VcVars64
if (-not $vcVars) {
    throw "Could not locate Visual Studio 2022 vcvars64.bat. Install VS 2022 C++ Desktop Build Tools."
}

New-Item -ItemType Directory -Force -Path $BuildDir, $DistDir | Out-Null

# Build via temporary batch wrapper to avoid cmd.exe quoting issues with parentheses in path
$wrapperBat = Join-Path $BuildDir "_compile.bat"
@"
@echo off
call "$vcVars" >nul
if errorlevel 1 exit /b 1
cl /nologo /std:c++20 /O2 /Os /GL /MT /W4 /WX /EHsc /utf-8 /GS /guard:cf /LD /Fo"$BuildDir\ShellExt.obj" "$SrcFile" ole32.lib shlwapi.lib shell32.lib user32.lib /link /LTCG /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT /GUARD:CF /DEF:"$DefFile" /IMPLIB:"$BuildDir\Smart7zShellExt.lib" /OUT:"$OutDll"
exit /b %ERRORLEVEL%
"@ | Set-Content -Path $wrapperBat -Encoding ASCII

Write-Host "[C++20] Compiling Smart7zShellExt.dll (static /MT, /O2 /Os /GL)..."
& $wrapperBat
$rc = $LASTEXITCODE
Remove-Item -Path $wrapperBat -Force -ErrorAction SilentlyContinue

if ($rc -ne 0) {
    throw "MSVC compilation failed with exit code $rc"
}

$dllInfo = Get-Item $OutDll
Write-Host ("  Built: {0} ({1:N0} bytes / {2:F1} KB)" -f $dllInfo.FullName, $dllInfo.Length, ($dllInfo.Length / 1KB)) -ForegroundColor Green

if (-not $SkipCopyToDist) {
    try {
        Copy-Item -Path $OutDll -Destination $DistDll -Force
        Write-Host "  Copied to: $DistDll" -ForegroundColor Green
    } catch {
        Write-Warning "Could not overwrite $DistDll (may be loaded by explorer.exe). Built output is available at $OutDll."
        throw
    }
}
