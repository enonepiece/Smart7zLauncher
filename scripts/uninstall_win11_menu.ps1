#Requires -RunAsAdministrator
<#
.SYNOPSIS
    Removes the Smart7zLauncher Windows 11 Sparse Package and its local test signing certificate.
#>
[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'

$PackageName = 'Smart7zLauncher.ShellExt'
$CertSubject = 'CN=Smart7zLauncherDev'

Write-Host '=== Smart7zLauncher Windows 11 Sparse Package Uninstaller ===' -ForegroundColor Cyan

# Remove Sparse Package
$Packages = Get-AppxPackage -Name $PackageName -ErrorAction SilentlyContinue
if ($Packages) {
    foreach ($pkg in $Packages) {
        Write-Host "Removing package: $($pkg.PackageFullName)" -ForegroundColor Yellow
        Remove-AppxPackage -Package $pkg.PackageFullName
    }
} else {
    Write-Host "Package '$PackageName' is not currently registered." -ForegroundColor DarkGray
}

# Remove Win32 Start Menu shortcut if present
$ShortcutPath = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\Smart7zLauncher.lnk'
if (Test-Path -LiteralPath $ShortcutPath) {
    Write-Host "Removing Start Menu shortcut: $ShortcutPath" -ForegroundColor Yellow
    Remove-Item -LiteralPath $ShortcutPath -Force -ErrorAction SilentlyContinue
}

# Remove test certificates from TrustedPeople and CurrentUser\My
foreach ($storePath in @('Cert:\LocalMachine\TrustedPeople', 'Cert:\CurrentUser\My')) {
    $certs = Get-ChildItem -Path $storePath -ErrorAction SilentlyContinue |
        Where-Object { $_.Subject -eq $CertSubject }
    foreach ($c in $certs) {
        Write-Host "Removing certificate ($($c.Thumbprint)) from $storePath" -ForegroundColor Yellow
        Remove-Item -Path $c.PSPath -Force
    }
}

Write-Host ''
Write-Host 'Uninstall complete!' -ForegroundColor Green
Write-Host 'Restarting explorer.exe may be needed if the DLL is still loaded.'
