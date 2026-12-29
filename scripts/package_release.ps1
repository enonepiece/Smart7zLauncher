param(
    [string]$Version = "1.0.0",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"

$Root = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
$DistDir = Join-Path $Root "dist"
$ReleaseDir = Join-Path $Root "release"
$PackageName = "Smart7zLauncher-v$Version-win-x64"
$StagingRoot = Join-Path $ReleaseDir "staging"
$StagingDir = Join-Path $StagingRoot $PackageName
$ZipPath = Join-Path $ReleaseDir "$PackageName.zip"
$ShaPath = "$ZipPath.sha256"

Write-Host "========================================================" -ForegroundColor Cyan
Write-Host "  Smart7zLauncher Release Packager ($PackageName)" -ForegroundColor Cyan
Write-Host "========================================================" -ForegroundColor Cyan

if (-not $SkipBuild) {
    $buildBat = Join-Path $Root "scripts\build.bat"
    Write-Host "[1/4] Building binaries via scripts\build.bat..."
    & $buildBat
    if ($LASTEXITCODE -ne 0) {
        throw "Build failed with exit code $LASTEXITCODE"
    }
} else {
    Write-Host "[1/4] Skipping build (-SkipBuild specified)."
}

Write-Host "[2/4] Preparing staging directory..."
if (Test-Path $StagingRoot) {
    Remove-Item -Path $StagingRoot -Recurse -Force
}
New-Item -ItemType Directory -Path $StagingDir -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $StagingDir "integration") -Force | Out-Null
New-Item -ItemType Directory -Path (Join-Path $StagingDir "Assets") -Force | Out-Null

$requiredFiles = @(
    @{ Src = (Join-Path $DistDir "Smart7zLauncher.exe"); Dst = (Join-Path $StagingDir "Smart7zLauncher.exe") },
    @{ Src = (Join-Path $DistDir "Smart7zShellExt.dll"); Dst = (Join-Path $StagingDir "Smart7zShellExt.dll") },
    @{ Src = (Join-Path $Root "packaging\Assets\StoreLogo.png"); Dst = (Join-Path $StagingDir "Assets\StoreLogo.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square44x44Logo.png"); Dst = (Join-Path $StagingDir "Assets\Square44x44Logo.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square44x44Logo.scale-150.png"); Dst = (Join-Path $StagingDir "Assets\Square44x44Logo.scale-150.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square44x44Logo.scale-200.png"); Dst = (Join-Path $StagingDir "Assets\Square44x44Logo.scale-200.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square44x44Logo.targetsize-32_altform-unplated.png"); Dst = (Join-Path $StagingDir "Assets\Square44x44Logo.targetsize-32_altform-unplated.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square44x44Logo.targetsize-48_altform-unplated.png"); Dst = (Join-Path $StagingDir "Assets\Square44x44Logo.targetsize-48_altform-unplated.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square44x44Logo.targetsize-64_altform-unplated.png"); Dst = (Join-Path $StagingDir "Assets\Square44x44Logo.targetsize-64_altform-unplated.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square44x44Logo.targetsize-96_altform-unplated.png"); Dst = (Join-Path $StagingDir "Assets\Square44x44Logo.targetsize-96_altform-unplated.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square44x44Logo.targetsize-256_altform-unplated.png"); Dst = (Join-Path $StagingDir "Assets\Square44x44Logo.targetsize-256_altform-unplated.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square150x150Logo.png"); Dst = (Join-Path $StagingDir "Assets\Square150x150Logo.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square150x150Logo.scale-150.png"); Dst = (Join-Path $StagingDir "Assets\Square150x150Logo.scale-150.png") },
    @{ Src = (Join-Path $Root "packaging\Assets\Square150x150Logo.scale-200.png"); Dst = (Join-Path $StagingDir "Assets\Square150x150Logo.scale-200.png") },
    @{ Src = (Join-Path $Root "README.md"); Dst = (Join-Path $StagingDir "README.md") },
    @{ Src = (Join-Path $Root "LICENSE"); Dst = (Join-Path $StagingDir "LICENSE") },
    @{ Src = (Join-Path $Root "integration\register_classic_menu.reg"); Dst = (Join-Path $StagingDir "integration\register_classic_menu.reg") },
    @{ Src = (Join-Path $Root "integration\nilesoft_7z_smart.nss"); Dst = (Join-Path $StagingDir "integration\nilesoft_7z_smart.nss") }
)

foreach ($item in $requiredFiles) {
    if (-not (Test-Path $item.Src)) {
        throw "Required file missing: $($item.Src)"
    }
    Copy-Item -Path $item.Src -Destination $item.Dst -Force
}

Write-Host "[3/4] Checking for forbidden files (no 7-Zip binaries, no symbols/certs)..."
$forbiddenNames = @("7z.exe", "7zG.exe", "7z.dll", "7za.exe")
$forbiddenExts = @(".pdb", ".cer", ".pfx", ".msix", ".appx", ".snk")

$stagedItems = Get-ChildItem -Path $StagingDir -Recurse -File
foreach ($file in $stagedItems) {
    if ($forbiddenNames -contains $file.Name) {
        throw "Forbidden file detected in release package: $($file.FullName)"
    }
    if ($forbiddenExts -contains $file.Extension.ToLowerInvariant()) {
        throw "Forbidden extension detected in release package: $($file.FullName)"
    }
}

Write-Host "[4/4] Creating zip archive and SHA-256 checksum..."
if (Test-Path $ZipPath) {
    Remove-Item -Path $ZipPath -Force
}
if (Test-Path $ShaPath) {
    Remove-Item -Path $ShaPath -Force
}

Compress-Archive -Path (Join-Path $StagingDir "*") -DestinationPath $ZipPath -CompressionLevel Optimal -Force
$hash = (Get-FileHash -Path $ZipPath -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $(Split-Path -Leaf $ZipPath)" | Set-Content -Path $ShaPath -Encoding ASCII

Remove-Item -Path $StagingRoot -Recurse -Force

$zipInfo = Get-Item $ZipPath
Write-Host ""
Write-Host "Release package created successfully!" -ForegroundColor Green
Write-Host "  File  : $($zipInfo.FullName)"
Write-Host "  Size  : $([math]::Round($zipInfo.Length / 1KB, 1)) KB ($($zipInfo.Length) bytes)"
Write-Host "  SHA256: $hash"
Write-Host "  Hash  : $ShaPath"
