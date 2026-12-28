param(
    [switch]$SkipTests
)

$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$SrcDir = Join-Path $Root "src\CoreCpp"
$BuildDir = Join-Path $SrcDir "build"
$TestZip = Join-Path $Root "release\Smart7zLauncher-v1.0.0-win-x64.zip"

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

    if ($env:VSINSTALLDIR) {
        $vc = Join-Path $env:VSINSTALLDIR "VC\Auxiliary\Build\vcvars64.bat"
        if (Test-Path $vc) { return $vc }
    }

    return $null
}

$vcVars = Find-VcVars64
if (-not $vcVars) {
    throw "Could not locate Visual Studio 2022 vcvars64.bat."
}

New-Item -ItemType Directory -Force -Path $BuildDir | Out-Null

$wrapperBat = Join-Path $BuildDir "_build_core.bat"
$libSources = @(
    "UiSettings.cpp",
    "ZipFastReader.cpp",
    "SevenZipEngine.cpp",
    "PasswordStore.cpp",
    "UpdateChecker.cpp",
    "FileAssoc.cpp"
) | ForEach-Object { "`"$SrcDir\$_`"" }
$srcList = $libSources -join " "

$testBlock = if (-not $SkipTests) {
@"
echo [C++20] Compiling CoreTests.exe...
cl /nologo /std:c++20 /O2 /GL /MT /W4 /WX /EHsc /utf-8 /GS /guard:cf /Fo"$BuildDir\CoreTests.obj" "$SrcDir\tests\CoreTests.cpp" "$BuildDir\smart7z_core.lib" crypt32.lib winhttp.lib version.lib ole32.lib shell32.lib shlwapi.lib advapi32.lib /link /LTCG /DYNAMICBASE /NXCOMPAT /GUARD:CF /OUT:"$BuildDir\CoreTests.exe"
if errorlevel 1 exit /b 1
echo [C++20] Running CoreTests.exe...
"$BuildDir\CoreTests.exe" "$TestZip"
if errorlevel 1 exit /b 1
"@
} else { "" }

@"
@echo off
call "$vcVars" >nul
if errorlevel 1 exit /b 1
echo [C++20] Compiling smart7z_core.lib...
cl /nologo /std:c++20 /O2 /GL /MT /W4 /WX /EHsc /utf-8 /GS /guard:cf /c /Fo"$BuildDir\\" $srcList
if errorlevel 1 exit /b 1
lib /nologo /LTCG /OUT:"$BuildDir\smart7z_core.lib" "$BuildDir\UiSettings.obj" "$BuildDir\ZipFastReader.obj" "$BuildDir\SevenZipEngine.obj" "$BuildDir\PasswordStore.obj" "$BuildDir\UpdateChecker.obj" "$BuildDir\FileAssoc.obj"
if errorlevel 1 exit /b 1
$testBlock
exit /b 0
"@ | Set-Content -Path $wrapperBat -Encoding ASCII

& $wrapperBat
$rc = $LASTEXITCODE
Remove-Item -Path $wrapperBat -Force -ErrorAction SilentlyContinue
if ($rc -ne 0) {
    throw "CoreCpp build/tests failed with exit code $rc"
}
