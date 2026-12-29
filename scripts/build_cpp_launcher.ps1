param(
    [switch]$SkipCoreBuild,
    [switch]$SkipCopyToDist,
    [string]$OutputExeName = "Smart7zLauncher.exe"
)

$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$CoreBuild = Join-Path $Root "src\CoreCpp\build"
$SrcDir = Join-Path $Root "src\LauncherCpp"
$BuildDir = Join-Path $SrcDir "build"
$DistDir = Join-Path $Root "dist"
$DistExe = Join-Path $DistDir $OutputExeName

if (-not $SkipCoreBuild -or -not (Test-Path (Join-Path $CoreBuild "smart7z_core.lib"))) {
    & (Join-Path $PSScriptRoot "build_cpp_core.ps1") -SkipTests
}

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

$wrapperBat = Join-Path $BuildDir "_build_launcher.bat"
$cppFiles = @(
    "Win32Theme.cpp",
    "ProgressDialog.cpp",
    "CommonDialogs.cpp",
    "SmartOperations.cpp",
    "FeatureDialogs.cpp",
    "PreviewPane.cpp",
    "ArchiveViewerWindow.cpp",
    "main.cpp"
)
$srcList = ($cppFiles | ForEach-Object { "`"$SrcDir\$_`"" }) -join " "
$objList = ($cppFiles | ForEach-Object { "`"$BuildDir\$([IO.Path]::GetFileNameWithoutExtension($_)).obj`"" }) -join " "

@"
@echo off
call "$vcVars" >nul
if errorlevel 1 exit /b 1
pushd "$SrcDir"
rc /nologo /fo"$BuildDir\Smart7zLauncherCpp.res" "Smart7zFast.rc"
if errorlevel 1 (
    popd
    exit /b 1
)
popd
echo [C++20] Compiling $OutputExeName (static /MT, /O2 /GL)...
cl /nologo /std:c++20 /O2 /GL /MT /W4 /WX /EHsc /utf-8 /GS /guard:cf /c /Fo"$BuildDir\\" $srcList
if errorlevel 1 exit /b 1
link /nologo /SUBSYSTEM:WINDOWS /LTCG /OPT:REF /OPT:ICF /DYNAMICBASE /NXCOMPAT /GUARD:CF /OUT:"$BuildDir\$OutputExeName" $objList "$BuildDir\Smart7zLauncherCpp.res" "$CoreBuild\smart7z_core.lib" comctl32.lib comdlg32.lib dwmapi.lib gdiplus.lib shcore.lib uxtheme.lib windowscodecs.lib gdi32.lib user32.lib ole32.lib oleaut32.lib shell32.lib shlwapi.lib advapi32.lib crypt32.lib winhttp.lib version.lib
if errorlevel 1 exit /b 1
exit /b 0
"@ | Set-Content -Path $wrapperBat -Encoding ASCII

& $wrapperBat
$rc = $LASTEXITCODE
Remove-Item -Path $wrapperBat -Force -ErrorAction SilentlyContinue
if ($rc -ne 0) {
    throw "Smart7zLauncherCpp build failed with exit code $rc"
}

$outExe = Join-Path $BuildDir $OutputExeName
$exeInfo = Get-Item $outExe
Write-Host ("  Built: {0} ({1:N0} bytes / {2:F1} KB)" -f $exeInfo.FullName, $exeInfo.Length, ($exeInfo.Length / 1KB)) -ForegroundColor Green

if (-not $SkipCopyToDist) {
    New-Item -ItemType Directory -Force -Path $DistDir | Out-Null
    Copy-Item -Path $outExe -Destination $DistExe -Force
    Write-Host "  Copied to: $DistExe" -ForegroundColor Green
}
