using System;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Security.Principal;
using System.Text;
using System.Windows.Forms;
using Microsoft.Win32;

namespace Smart7zLauncher
{
    /// <summary>
    /// Self-contained Windows 11 Sparse Package registrar built into Smart7zLauncher.exe.
    /// Extracts embedded AppxManifest.xml & Assets, packs & signs Smart7zSparse.msix using
    /// the latest installed Windows SDK, and registers/unregisters via Add-AppxPackage.
    /// </summary>
    public static class Win11ContextMenuRegistrar
    {
        private const string PackageName = "Smart7zLauncher.ShellExt";
        private const string CertSubject = "CN=Smart7zLauncherDev";
        private const string ManifestResource = "Smart7zLauncher.Packaging.AppxManifest.xml";

        private static readonly string[] AssetFiles =
        {
            "StoreLogo.png",
            "Square44x44Logo.png",
            "Square150x150Logo.png"
        };

        public static bool IsAdministrator()
        {
            try
            {
                using (var identity = WindowsIdentity.GetCurrent())
                {
                    var principal = new WindowsPrincipal(identity);
                    return principal.IsInRole(WindowsBuiltInRole.Administrator);
                }
            }
            catch
            {
                return false;
            }
        }

        public static bool IsRegistered()
        {
            try
            {
                using (var key = Registry.CurrentUser.OpenSubKey(
                    @"Software\Classes\Local Settings\Software\Microsoft\Windows\CurrentVersion\AppModel\Repository\Packages"))
                {
                    if (key == null)
                        return false;

                    return key.GetSubKeyNames()
                        .Any(name => name.StartsWith(PackageName + "_", StringComparison.OrdinalIgnoreCase));
                }
            }
            catch
            {
                return false;
            }
        }

        public static bool InstallInteractive(IWin32Window owner)
        {
            if (!IsAdministrator())
            {
                return RelaunchElevated("--install-win11-menu", owner);
            }

            string exeDir = Path.GetDirectoryName(Application.ExecutablePath) ?? string.Empty;
            string error;
            if (!InstallCore(exeDir, out error))
            {
                MessageBox.Show(
                    owner,
                    "安裝 Windows 11 第一層右鍵選單失敗：\n\n" + error,
                    "Smart7zLauncher - 安裝失敗",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Error);
                return false;
            }

            DialogResult reply = MessageBox.Show(
                owner,
                "Windows 11 第一層右鍵選單（Sparse Package）已註冊成功！\n\n是否立即重新啟動檔案總管 (explorer.exe) 以立即套用？",
                "Smart7zLauncher - 安裝完成",
                MessageBoxButtons.YesNo,
                MessageBoxIcon.Information);

            if (reply == DialogResult.Yes)
            {
                RestartExplorer();
            }

            return true;
        }

        public static bool UninstallInteractive(IWin32Window owner)
        {
            if (!IsAdministrator())
            {
                return RelaunchElevated("--uninstall-win11-menu", owner);
            }

            string exeDir = Path.GetDirectoryName(Application.ExecutablePath) ?? string.Empty;
            string error;
            if (!UninstallCore(exeDir, out error))
            {
                MessageBox.Show(
                    owner,
                    "移除 Windows 11 第一層右鍵選單失敗：\n\n" + error,
                    "Smart7zLauncher - 移除失敗",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Error);
                return false;
            }

            MessageBox.Show(
                owner,
                "已乾淨移除 Windows 11 第一層右鍵選單與測試憑證。\n\n若 DLL 仍被檔案總管載入，重新啟動檔案總管後即可完全釋放。",
                "Smart7zLauncher - 移除完成",
                MessageBoxButtons.OK,
                MessageBoxIcon.Information);
            return true;
        }

        public static bool InstallCore(string exeDir, out string errorMessage)
        {
            errorMessage = null;

            string shellExtDll = Path.Combine(exeDir, "Smart7zShellExt.dll");
            if (!File.Exists(shellExtDll))
            {
                errorMessage = $"找不到同目錄下的 Smart7zShellExt.dll：\n{shellExtDll}";
                return false;
            }

            string stagingDir = Path.Combine(Path.GetTempPath(), $"Smart7zPkg_{Guid.NewGuid():N}");
            string msixPath = Path.Combine(exeDir, "Smart7zSparse.msix");

            try
            {
                ExtractEmbeddedPackaging(stagingDir);

                string psScript = BuildInstallPowerShellScript(stagingDir, msixPath, exeDir);
                string output;
                int exitCode = RunHiddenPowerShell(psScript, out output);
                if (exitCode != 0)
                {
                    errorMessage = string.IsNullOrWhiteSpace(output)
                        ? $"註冊流程失敗 (ExitCode={exitCode})。"
                        : output.Trim();
                    return false;
                }

                return true;
            }
            catch (Exception ex)
            {
                errorMessage = ex.Message;
                return false;
            }
            finally
            {
                try
                {
                    if (Directory.Exists(stagingDir))
                        Directory.Delete(stagingDir, true);
                }
                catch
                {
                }
            }
        }

        public static bool UninstallCore(string exeDir, out string errorMessage)
        {
            errorMessage = null;
            string msixPath = Path.Combine(exeDir, "Smart7zSparse.msix");

            try
            {
                string psScript = $@"
$ErrorActionPreference = 'Stop'
$pkgs = Get-AppxPackage -Name '{PackageName}' -ErrorAction SilentlyContinue
if ($pkgs) {{
    foreach ($p in $pkgs) {{
        Remove-AppxPackage -Package $p.PackageFullName
    }}
}}
foreach ($store in @('Cert:\LocalMachine\TrustedPeople', 'Cert:\CurrentUser\My')) {{
    $certs = Get-ChildItem -Path $store -ErrorAction SilentlyContinue | Where-Object {{ $_.Subject -eq '{CertSubject}' }}
    foreach ($c in $certs) {{
        Remove-Item -Path $c.PSPath -Force
    }}
}}
";
                string output;
                int exitCode = RunHiddenPowerShell(psScript, out output);
                if (exitCode != 0)
                {
                    errorMessage = string.IsNullOrWhiteSpace(output)
                        ? $"移除流程失敗 (ExitCode={exitCode})。"
                        : output.Trim();
                    return false;
                }

                try
                {
                    if (File.Exists(msixPath))
                        File.Delete(msixPath);
                }
                catch
                {
                }

                return true;
            }
            catch (Exception ex)
            {
                errorMessage = ex.Message;
                return false;
            }
        }

        private static bool RelaunchElevated(string flag, IWin32Window owner)
        {
            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = Application.ExecutablePath,
                    Arguments = flag,
                    UseShellExecute = true,
                    Verb = "runas"
                };

                using (var proc = Process.Start(psi))
                {
                    if (proc == null)
                        return false;

                    proc.WaitForExit();
                    return proc.ExitCode == 0;
                }
            }
            catch (Win32Exception)
            {
                // User cancelled UAC
                return false;
            }
            catch (Exception ex)
            {
                MessageBox.Show(
                    owner,
                    $"無法以系統管理員身分啟動：\n{ex.Message}",
                    "Smart7zLauncher 錯誤",
                    MessageBoxButtons.OK,
                    MessageBoxIcon.Error);
                return false;
            }
        }

        private static void ExtractEmbeddedPackaging(string stagingDir)
        {
            var asm = Assembly.GetExecutingAssembly();
            string assetsDir = Path.Combine(stagingDir, "Assets");
            Directory.CreateDirectory(assetsDir);

            ExtractResourceToFile(asm, ManifestResource, Path.Combine(stagingDir, "AppxManifest.xml"));
            foreach (string asset in AssetFiles)
            {
                ExtractResourceToFile(
                    asm,
                    "Smart7zLauncher.Packaging.Assets." + asset,
                    Path.Combine(assetsDir, asset));
            }
        }

        private static void ExtractResourceToFile(Assembly asm, string resourceName, string targetPath)
        {
            using (Stream stream = asm.GetManifestResourceStream(resourceName))
            {
                if (stream == null)
                    throw new InvalidOperationException($"Missing embedded resource: {resourceName}");

                using (var fs = File.Create(targetPath))
                {
                    stream.CopyTo(fs);
                }
            }
        }

        private static string BuildInstallPowerShellScript(string stagingDir, string msixPath, string externalLocation)
        {
            string sDir = EscapePsSingleQuoted(stagingDir);
            string mPath = EscapePsSingleQuoted(msixPath);
            string extLoc = EscapePsSingleQuoted(externalLocation);

            return $@"
$ErrorActionPreference = 'Stop'
$SdkBinRoot = 'C:\Program Files (x86)\Windows Kits\10\bin'
if (-not (Test-Path $SdkBinRoot)) {{
    throw '找不到 Windows SDK 工具目錄 (Windows Kits\10\bin)。'
}}
$ValidSdk = Get-ChildItem -Path $SdkBinRoot -Directory |
    Where-Object {{ $_.Name -match '^\d+\.\d+\.\d+\.\d+$' }} |
    ForEach-Object {{
        $m = Join-Path $_.FullName 'x64\makeappx.exe'
        $s = Join-Path $_.FullName 'x64\signtool.exe'
        if ((Test-Path $m) -and (Test-Path $s)) {{
            [PSCustomObject]@{{ Version = [Version]$_.Name; MakeAppx = $m; SignTool = $s }}
        }}
    }} |
    Sort-Object Version -Descending |
    Select-Object -First 1

if (-not $ValidSdk) {{
    throw '找不到同時包含 x64\makeappx.exe 與 x64\signtool.exe 的 Windows SDK 版本。'
}}

$Cert = Get-ChildItem -Path 'Cert:\CurrentUser\My' |
    Where-Object {{ $_.Subject -eq '{CertSubject}' -and $_.NotAfter -gt (Get-Date).AddDays(1) }} |
    Sort-Object NotAfter -Descending |
    Select-Object -First 1

if (-not $Cert) {{
    $Cert = New-SelfSignedCertificate `
        -Type Custom `
        -Subject '{CertSubject}' `
        -KeyUsage DigitalSignature `
        -FriendlyName 'Smart7zLauncher Dev Signing Certificate' `
        -CertStoreLocation 'Cert:\CurrentUser\My' `
        -TextExtension @('2.5.29.37={{text}}1.3.6.1.5.5.7.3.3', '2.5.29.19={{text}}')
}}

$Trusted = Get-ChildItem -Path 'Cert:\LocalMachine\TrustedPeople' -ErrorAction SilentlyContinue |
    Where-Object {{ $_.Thumbprint -eq $Cert.Thumbprint }}
if (-not $Trusted) {{
    $TempCer = Join-Path $env:TEMP 'Smart7zLauncherDev.cer'
    Export-Certificate -Cert $Cert -FilePath $TempCer -Force | Out-Null
    try {{
        Import-Certificate -FilePath $TempCer -CertStoreLocation 'Cert:\LocalMachine\TrustedPeople' | Out-Null
    }} finally {{
        Remove-Item -Path $TempCer -Force -ErrorAction SilentlyContinue
    }}
}}

$outPack = & $ValidSdk.MakeAppx pack /d '{sDir}' /p '{mPath}' /nv /o 2>&1
if ($LASTEXITCODE -ne 0) {{
    throw ('makeappx.exe 打包失敗：' + ($outPack -join ""`n""))
}}

$outSign = & $ValidSdk.SignTool sign /fd SHA256 /sha1 $Cert.Thumbprint /s My '{mPath}' 2>&1
if ($LASTEXITCODE -ne 0) {{
    throw ('signtool.exe 簽章失敗：' + ($outSign -join ""`n""))
}}

$Existing = Get-AppxPackage -Name '{PackageName}' -ErrorAction SilentlyContinue
if ($Existing) {{
    Remove-AppxPackage -Package $Existing.PackageFullName
}}

Add-AppxPackage -Path '{mPath}' -ExternalLocation '{extLoc}'
";
        }

        private static int RunHiddenPowerShell(string script, out string output)
        {
            string tempScript = Path.Combine(Path.GetTempPath(), $"Smart7zReg_{Guid.NewGuid():N}.ps1");
            File.WriteAllText(tempScript, script, new UTF8Encoding(true));

            try
            {
                var psi = new ProcessStartInfo
                {
                    FileName = "powershell.exe",
                    Arguments = $"-NoProfile -NonInteractive -ExecutionPolicy Bypass -File \"{tempScript}\"",
                    UseShellExecute = false,
                    CreateNoWindow = true,
                    RedirectStandardOutput = true,
                    RedirectStandardError = true,
                    StandardOutputEncoding = Encoding.UTF8,
                    StandardErrorEncoding = Encoding.UTF8
                };

                using (var proc = Process.Start(psi))
                {
                    if (proc == null)
                    {
                        output = "無法啟動 powershell.exe。";
                        return 1;
                    }

                    string stdout = proc.StandardOutput.ReadToEnd();
                    string stderr = proc.StandardError.ReadToEnd();
                    proc.WaitForExit();

                    output = string.IsNullOrWhiteSpace(stderr) ? stdout : (stdout + Environment.NewLine + stderr).Trim();
                    return proc.ExitCode;
                }
            }
            finally
            {
                try { File.Delete(tempScript); } catch { }
            }
        }

        private static void RestartExplorer()
        {
            try
            {
                foreach (var p in Process.GetProcessesByName("explorer"))
                {
                    try { p.Kill(); } catch { }
                }
                Process.Start("explorer.exe");
            }
            catch
            {
            }
        }

        private static string EscapePsSingleQuoted(string value)
        {
            return (value ?? string.Empty).Replace("'", "''");
        }
    }
}
