#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Packages, signs, and registers the Smart7zLauncher Windows 11 Sparse Package context menu.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'

$RootDir = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
$DistDir = Join-Path $RootDir 'dist'
$PackagingDir = Join-Path $RootDir 'packaging'
$MsixPath = Join-Path $DistDir 'Smart7zSparse.msix'
$CertSubject = 'CN=Smart7zLauncherDev'
$PackageName = 'Smart7zLauncher.ShellExt'

Write-Host '=== Smart7zLauncher Windows 11 Sparse Package Installer ===' -ForegroundColor Cyan

try {
    # Verify build outputs exist
    $LauncherExe = Join-Path $DistDir 'Smart7zLauncher.exe'
    $ShellExtDll = Join-Path $DistDir 'Smart7zShellExt.dll'
    if (-not (Test-Path $LauncherExe) -or -not (Test-Path $ShellExtDll)) {
        throw "Build artifacts not found in '$DistDir'. Please run scripts\build.bat first."
    }

    # Locate latest Windows SDK directory that contains BOTH x64\makeappx.exe and x64\signtool.exe
    $SdkBinRoot = 'C:\Program Files (x86)\Windows Kits\10\bin'
    if (-not (Test-Path $SdkBinRoot)) {
        throw "Windows SDK bin directory not found at '$SdkBinRoot'."
    }

    $ValidSdk = Get-ChildItem -Path $SdkBinRoot -Directory |
        Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
        ForEach-Object {
            $makeAppx = Join-Path $_.FullName 'x64\makeappx.exe'
            $signTool = Join-Path $_.FullName 'x64\signtool.exe'
            if ((Test-Path $makeAppx) -and (Test-Path $signTool)) {
                [PSCustomObject]@{
                    Version  = [Version]$_.Name
                    MakeAppx = $makeAppx
                    SignTool = $signTool
                }
            }
        } |
        Sort-Object Version -Descending |
        Select-Object -First 1

    if (-not $ValidSdk) {
        throw "Could not find a Windows SDK version containing both x64\makeappx.exe and x64\signtool.exe under '$SdkBinRoot'."
    }

    Write-Host "[1/5] Using Windows SDK: $($ValidSdk.Version)" -ForegroundColor Green
    Write-Host "  makeappx: $($ValidSdk.MakeAppx)"
    Write-Host "  signtool: $($ValidSdk.SignTool)"

    # Create or reuse self-signed code signing certificate
    $Cert = Get-ChildItem -Path 'Cert:\CurrentUser\My' |
        Where-Object { $_.Subject -eq $CertSubject -and $_.NotAfter -gt (Get-Date).AddDays(1) } |
        Sort-Object NotAfter -Descending |
        Select-Object -First 1

    if (-not $Cert) {
        Write-Host "[2/5] Creating self-signed test certificate ($CertSubject)..." -ForegroundColor Yellow
        $Cert = New-SelfSignedCertificate `
            -Type Custom `
            -Subject $CertSubject `
            -KeyUsage DigitalSignature `
            -FriendlyName 'Smart7zLauncher Dev Signing Certificate' `
            -CertStoreLocation 'Cert:\CurrentUser\My' `
            -TextExtension @('2.5.29.37={text}1.3.6.1.5.5.7.3.3', '2.5.29.19={text}')
    } else {
        Write-Host "[2/5] Reusing existing certificate: $($Cert.Thumbprint)" -ForegroundColor Green
    }

    # Import public certificate into LocalMachine\TrustedPeople
    $TrustedMatch = Get-ChildItem -Path 'Cert:\LocalMachine\TrustedPeople' -ErrorAction SilentlyContinue |
        Where-Object { $_.Thumbprint -eq $Cert.Thumbprint }

    if (-not $TrustedMatch) {
        Write-Host '  Importing certificate into Cert:\LocalMachine\TrustedPeople...' -ForegroundColor Yellow
        $TempCer = Join-Path $env:TEMP 'Smart7zLauncherDev.cer'
        Export-Certificate -Cert $Cert -FilePath $TempCer -Force | Out-Null
        try {
            Import-Certificate -FilePath $TempCer -CertStoreLocation 'Cert:\LocalMachine\TrustedPeople' | Out-Null
        } finally {
            Remove-Item -Path $TempCer -Force -ErrorAction SilentlyContinue
        }
    }

    # Deploy 256px/300px-only MRT Assets into dist\Assets\ (ExternalLocation)
    $DistAssetsDir = Join-Path $DistDir 'Assets'
    if (Test-Path $DistAssetsDir) { Remove-Item -Path $DistAssetsDir -Recurse -Force }
    New-Item -ItemType Directory -Path $DistAssetsDir -Force | Out-Null
    $CopyHighResAssets = {
        param([string]$TargetDir)
        $srcStore = Join-Path $PackagingDir 'Assets\StoreLogo.png'
        $src44    = Join-Path $PackagingDir 'Assets\Square44x44Logo.png'
        $src150   = Join-Path $PackagingDir 'Assets\Square150x150Logo.png'
        Copy-Item -Path $srcStore -Destination (Join-Path $TargetDir 'StoreLogo.png') -Force
        Copy-Item -Path $src44    -Destination (Join-Path $TargetDir 'Square44x44Logo.png') -Force
        Copy-Item -Path $src44    -Destination (Join-Path $TargetDir 'Square44x44Logo.scale-100.png') -Force
        Copy-Item -Path $src44    -Destination (Join-Path $TargetDir 'Square44x44Logo.scale-150.png') -Force
        Copy-Item -Path $src44    -Destination (Join-Path $TargetDir 'Square44x44Logo.scale-200.png') -Force
        Copy-Item -Path $src44    -Destination (Join-Path $TargetDir 'Square44x44Logo.targetsize-256.png') -Force
        Copy-Item -Path $src44    -Destination (Join-Path $TargetDir 'Square44x44Logo.targetsize-256_altform-unplated.png') -Force
        Copy-Item -Path $src150   -Destination (Join-Path $TargetDir 'Square150x150Logo.png') -Force
        Copy-Item -Path $src150   -Destination (Join-Path $TargetDir 'Square150x150Logo.scale-150.png') -Force
        Copy-Item -Path $src150   -Destination (Join-Path $TargetDir 'Square150x150Logo.scale-200.png') -Force
    }
    & $CopyHighResAssets $DistAssetsDir

    # Stage packaging files into temp folder and generate single merged resources.pri via makepri.exe
    $StageDir = Join-Path $env:TEMP 'Smart7zSparseStage'
    if (Test-Path $StageDir) { Remove-Item -Path $StageDir -Recurse -Force }
    New-Item -ItemType Directory -Path (Join-Path $StageDir 'Assets') -Force | Out-Null
    Copy-Item -Path (Join-Path $PackagingDir 'AppxManifest.xml') -Destination $StageDir -Force
    & $CopyHighResAssets (Join-Path $StageDir 'Assets')

    $MakePri = Join-Path (Split-Path $ValidSdk.MakeAppx) 'makepri.exe'
    if (Test-Path $MakePri) {
        Write-Host '  Generating single merged resources.pri via makepri.exe...' -ForegroundColor Yellow
        $PriCfg = Join-Path $env:TEMP 'Smart7zPriConfig.xml'
        & $MakePri createconfig /cf $PriCfg /dq zh-TW /o | Out-Null
        (Get-Content $PriCfg -Raw) -replace '(?s)<packaging>.*?</packaging>', '' | Set-Content $PriCfg -Encoding UTF8
        $outPri = & $MakePri new /pr $StageDir /cf $PriCfg /mn (Join-Path $StageDir 'AppxManifest.xml') /of (Join-Path $StageDir 'resources.pri') /o 2>&1
        Remove-Item $PriCfg -Force -ErrorAction SilentlyContinue
        if ($LASTEXITCODE -ne 0) {
            throw ("makepri.exe failed with exit code ${LASTEXITCODE}: " + ($outPri -join "`n"))
        }
    }

    # Pack Sparse MSIX
    Write-Host '[3/5] Packing Sparse Package MSIX...' -ForegroundColor Yellow
    & $ValidSdk.MakeAppx pack /d $StageDir /p $MsixPath /nv /o
    Remove-Item -Path $StageDir -Recurse -Force -ErrorAction SilentlyContinue
    if ($LASTEXITCODE -ne 0) {
        throw "makeappx.exe failed with exit code $LASTEXITCODE."
    }

    # Sign Sparse MSIX
    Write-Host '[4/5] Signing Sparse Package MSIX...' -ForegroundColor Yellow
    & $ValidSdk.SignTool sign /fd SHA256 /sha1 $Cert.Thumbprint /s My $MsixPath
    if ($LASTEXITCODE -ne 0) {
        throw "signtool.exe failed with exit code $LASTEXITCODE."
    }

    # Remove existing version if already registered
    $Existing = Get-AppxPackage -Name $PackageName -ErrorAction SilentlyContinue
    if ($Existing) {
        Write-Host "  Removing previously registered package ($($Existing.PackageFullName))..." -ForegroundColor Yellow
        Remove-AppxPackage -Package $Existing.PackageFullName
    }

    # Register Sparse Package pointing to dist\ as ExternalLocation
    Write-Host "[5/5] Registering Sparse Package with ExternalLocation: $DistDir" -ForegroundColor Yellow
    Add-AppxPackage -Path $MsixPath -ExternalLocation $DistDir

    # Create/update standard Win32 Start Menu shortcut for crisp native .ico in Windows 11 Search
    $ShortcutPath = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Smart7zLauncher.lnk'
    $WshShell = New-Object -ComObject WScript.Shell
    $Shortcut = $WshShell.CreateShortcut($ShortcutPath)
    $Shortcut.TargetPath = $LauncherExe
    $Shortcut.WorkingDirectory = $DistDir
    $Shortcut.IconLocation = "$LauncherExe,0"
    $Shortcut.Description = 'Smart7zLauncher'
    $Shortcut.Save()
    Write-Host "  Start Menu shortcut created: $ShortcutPath" -ForegroundColor Green

    Write-Host ''
    Write-Host 'Installation complete!' -ForegroundColor Green
    Write-Host 'Restarting Windows Explorer (explorer.exe) is recommended for the new menu to appear immediately.'
    $Reply = Read-Host 'Restart explorer.exe now? (Y/N)'
    if ($Reply -match '^[Yy]') {
        Stop-Process -Name explorer, SearchHost, StartMenuExperienceHost -Force -ErrorAction SilentlyContinue
        Start-Process explorer.exe
        Write-Host 'explorer.exe and Start Menu hosts restarted.' -ForegroundColor Green
    }
} catch {
    Write-Host ''
    Write-Host "[ERROR] $($_.Exception.Message)" -ForegroundColor Red
    Read-Host 'Press Enter to exit'
    exit 1
}
