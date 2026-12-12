#requires -Version 5.1
# SPDX-License-Identifier: MIT
[CmdletBinding()]
param([switch]$Install, [switch]$VerifyFiles, [switch]$CheckOnly, [switch]$Elevated)

$ErrorActionPreference = 'Stop'
$signer = '92AE51BC780CD44464D3E5724F36F8E5B3E135DC'
$payload = Join-Path $PSScriptRoot 'FixPack'
$manifest = Join-Path $PSScriptRoot 'release-fix.json'
$expectedManifest = '__MANIFEST_SHA256__'
$cache = Join-Path $env:SystemDrive 'UkeDrivers'
$systemDrivers = Join-Path $env:SystemRoot 'System32\drivers'
$guardKey = 'UkeBootDriverGuard.ps1'
$certKey = 'certs/MuxYangUkeCodeSign.cer'

function Assert-UkeDirectory([string]$Path) {
    $d = Get-Item -LiteralPath $Path -Force
    if (-not $d.PSIsContainer -or ($d.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
        throw "目录异常 $Path"
    }
}
function Assert-UkeDigest([string]$Path, [string]$Expected) {
    $f = Get-Item -LiteralPath $Path -Force
    if ($f.PSIsContainer -or ($f.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
        (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -ne $Expected) {
        throw "文件缺失或校验失败 $Path"
    }
}
function Get-UkeMap($Values) {
    $map = @{}
    foreach ($prop in $Values.PSObject.Properties) {
        $key = $prop.Name
        if ($key -notmatch '^[A-Za-z0-9_. /+-]+$' -or $key -match '(^|/)\.{0,2}(/|$)' -or
            $key -match '(?i)uke[-_]ufs' -or $prop.Value -notmatch '^[a-fA-F0-9]{64}$') {
            throw "清单项目异常 $key"
        }
        $map[$key] = $prop.Value
    }
    return $map
}
function Test-UkePlatform {
    if ($env:PROCESSOR_ARCHITECTURE -ne 'ARM64' -or -not [Environment]::Is64BitProcess -or
        [Environment]::OSVersion.Version.Build -lt 22000) {
        throw '请在小米平板 7 的 Windows 11 ARM64 原生 PowerShell 运行安装。'
    }
    $script:devices = @(Get-PnpDevice -PresentOnly)
    $ids = @($script:devices | ForEach-Object { $_.HardwareID })
    if ($ids -notcontains 'ACPI\UKEW6750' -or ($ids -notcontains 'ACPI\QCOM0732' -and $ids -notcontains 'ACPI\UKE0732')) {
        throw '未检测到小米平板 7 所需的 ACPI 硬件。'
    }
    if ($ids -notcontains 'ROOT\UKE_SOC_ARB' -and $ids -notcontains 'ACPI\UKEARB00') {
        throw '原始镜像的首次设备配置尚未完成。请等待首次桌面初始化结束后重试。'
    }
}
function Enable-UkeSigner {
    $certFile = Join-Path $payload $certKey
    Assert-UkeDigest $certFile $hashes[$certKey]
    $cert = [Security.Cryptography.X509Certificates.X509Certificate2]::new($certFile)
    if ($cert.Thumbprint -ne $signer -or $cert.HasPrivateKey) { throw '驱动证书指纹异常。' }
    if ((Get-Date) -lt $cert.NotBefore -or (Get-Date) -gt $cert.NotAfter) {
        throw '系统时间超出驱动证书有效期，请先同步日期和时间。'
    }
    foreach ($store in 'Root','TrustedPublisher') {
        $dest = "Cert:\LocalMachine\$store"
        if (-not (Test-Path -LiteralPath (Join-Path $dest $signer))) {
            Write-Host "正在安装本包专用驱动证书到 $store，指纹 $signer"
            $added = Import-Certificate -FilePath $certFile -CertStoreLocation $dest
            if ($added.Thumbprint -ne $signer) { throw '证书导入失败。' }
        }
    }
}
function Copy-UkeChecked([string]$Src, [string]$Root, [string]$Relative, [string]$Digest, [bool]$Seed = $false) {
    Assert-UkeDirectory $Root
    $dir = $Root
    $parts = @($Relative.Split('/'))
    for ($i = 0; $i -lt $parts.Length - 1; $i++) {
        $dir = Join-Path $dir $parts[$i]
        if (-not (Test-Path -LiteralPath $dir)) { [void][IO.Directory]::CreateDirectory($dir) }
        Assert-UkeDirectory $dir
    }
    $file = Join-Path $dir $parts[-1]
    if (Test-Path -LiteralPath $file) {
        $existing = Get-Item -Force -LiteralPath $file
        if ($existing.PSIsContainer -or ($existing.Attributes -band [IO.FileAttributes]::ReparsePoint)) { throw "目标路径异常 $file" }
        if ($Seed -and $existing.Length -gt 0) { return }
        if ((Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash -eq $Digest) { return }
    }
    $tempFile = Join-Path $dir ([guid]::NewGuid().ToString('N') + '.tmp')
    try {
        [IO.File]::Copy($Src, $tempFile)
        Assert-UkeDigest $tempFile $Digest
        if (Test-Path -LiteralPath $file) { [IO.File]::Replace($tempFile, $file, [NullString]::Value) }
        else { [IO.File]::Move($tempFile, $file) }
    } finally {
        if (Test-Path -LiteralPath $tempFile) { [IO.File]::Delete($tempFile) }
    }
    Assert-UkeDigest $file $Digest
}
function Add-UkeDriverSet([string]$Dir) {
    if (-not ('UkeDriverInstall' -as [type])) {
        Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public static class UkeDriverInstall {
    [DllImport("newdev.dll", EntryPoint="DiInstallDriverW", CharSet=CharSet.Unicode, ExactSpelling=true, SetLastError=true)]
    public static extern bool Stage(IntPtr hwnd, string directory, uint flags, out bool reboot);
}
"@
    }
    $needRestart = $false
    # DIIRFLAG_INSTALL_AS_SET stages the directory for the next shutdown.
    if (-not [UkeDriverInstall]::Stage([IntPtr]::Zero, $Dir, 0x40, [ref]$needRestart)) {
        $code = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        throw "Windows 暂存驱动失败，错误码 $code。请检查 Windows\INF\setupapi.dev.log。"
    }
}
function Register-UkeGuard([string]$Path) {
    $irisKey = 'HKLM:\SOFTWARE\UkeWoA'
    if (-not (Test-Path -LiteralPath $irisKey)) { New-Item -Path $irisKey | Out-Null }
    New-ItemProperty -LiteralPath $irisKey -Name IrisMftPending2612 -PropertyType DWord -Value 1 -Force | Out-Null
    $ps = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\powershell.exe'
    $action = New-ScheduledTaskAction -Execute $ps -Argument ('-NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "' + $Path + '"')
    $trigger = New-ScheduledTaskTrigger -AtStartup
    $trigger.Delay = 'PT5S'
    $principal = New-ScheduledTaskPrincipal -UserId 'SYSTEM' -LogonType ServiceAccount -RunLevel Highest
    $settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable -ExecutionTimeLimit (New-TimeSpan -Minutes 3)
    Register-ScheduledTask -TaskName 'UkeBootDriverGuard' -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null
}
function Initialize-UkeCountdown {
    if ('UkeRestartWindow' -as [type]) { return }
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -AssemblyName System.Drawing
    Add-Type -ReferencedAssemblies System.Windows.Forms,System.Drawing -TypeDefinition @"
using System;
using System.Diagnostics;
using System.Drawing;
using System.Runtime.InteropServices;
using System.Windows.Forms;

public sealed class UkeRestartWindow : Form, IMessageFilter {
    [DllImport("user32.dll")] private static extern IntPtr GetForegroundWindow();
    private readonly Stopwatch clock = new Stopwatch();
    private readonly Timer timer = new Timer();
    private readonly Label heading = new Label();

    public UkeRestartWindow() {
        Text = "小米平板 7 驱动修复";
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.FixedDialog;
        ControlBox = false;
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new Size(520, 158);
        BackColor = Color.White;
        heading.SetBounds(24, 14, 472, 48);
        heading.Font = new Font(SystemFonts.MessageBoxFont.FontFamily, 15, FontStyle.Bold);
        heading.ForeColor = Color.FromArgb(20, 66, 106);
        Label hint = new Label();
        hint.SetBounds(24, 76, 472, 75);
        hint.Font = new Font(SystemFonts.MessageBoxFont.FontFamily, 11);
        hint.Text = "如需取消，请激活本窗口，然后按任意键盘按键。\r\n触屏、鼠标操作或切换窗口不会取消重启。";
        Controls.Add(heading);
        Controls.Add(hint);
        timer.Interval = 40;
        timer.Tick += delegate { RefreshTime(); };
        Shown += delegate {
            Activate();
            clock.Start();
            RefreshTime();
            timer.Start();
        };
    }
    private void RefreshTime() {
        long remaining = 5000 - clock.ElapsedMilliseconds;
        if (remaining <= 0) {
            timer.Stop();
            DialogResult = DialogResult.Yes;
            return;
        }
        heading.Text = "安装成功，" + ((remaining + 999) / 1000) + " 秒后自动重启";
    }
    public static bool ShouldCancel(bool foreground, int message, long flags, long elapsed) {
        // Only a new WM_KEYDOWN or WM_SYSKEYDOWN while this dialog owns focus.
        return foreground && elapsed >= 0 && elapsed < 5000 &&
            (message == 0x100 || message == 0x104) && (flags & 0x40000000L) == 0;
    }
    public bool PreFilterMessage(ref Message message) {
        if (!clock.IsRunning || !IsHandleCreated ||
            !ShouldCancel(GetForegroundWindow() == Handle, message.Msg, message.LParam.ToInt64(), clock.ElapsedMilliseconds))
            return false;
        timer.Stop();
        DialogResult = DialogResult.Cancel;
        return true;
    }
    public bool WaitForTimeout() {
        Application.AddMessageFilter(this);
        try { return ShowDialog() == DialogResult.Yes && clock.ElapsedMilliseconds >= 5000; }
        finally { Application.RemoveMessageFilter(this); timer.Dispose(); }
    }
}
"@
}
function Wait-UkeRestart {
    try {
        if (-not [Environment]::UserInteractive -or [Console]::IsInputRedirected) { return $false }
        Initialize-UkeCountdown
        $window = New-Object UkeRestartWindow
        try { return $window.WaitForTimeout() }
        finally { $window.Dispose() }
    } catch {
        Write-Warning "无法显示重启倒计时，已保留当前会话。$($_.Exception.Message)"
        return $false
    }
}
function Start-UkeRestart {
    & (Join-Path $env:SystemRoot 'System32\shutdown.exe') /r /t 0
    if ($LASTEXITCODE -ne 0) { throw '自动重启请求未被接受。请手动重启。' }
}
function Invoke-UkeInstall {
    Enable-UkeSigner
    $job = Join-Path $env:ProgramFiles ('UkeWoA\ReleaseFix-' + $expectedManifest.Substring(0,12))
    $stage = Join-Path $job ('stage-' + [guid]::NewGuid().ToString('N'))
    [void][IO.Directory]::CreateDirectory($stage)
    Assert-UkeDirectory (Join-Path $env:ProgramFiles 'UkeWoA')
    Assert-UkeDirectory $job
    Assert-UkeDirectory $stage
    $names = @{}
    try {
        Write-Host '正在准备完整驱动集合并验证签名。'
        foreach ($key in $packages.Keys) {
            $name = [IO.Path]::GetFileName($key)
            if ($names.ContainsKey($name)) { throw "重复文件名 $name" }
            $names[$name] = $true
            $target = Join-Path $stage $name
            [IO.File]::Copy($packages[$key], $target)
            Assert-UkeDigest $target $allDigests[$key]
            if ($hashes.ContainsKey($key) -and $name -match '\.(sys|dll|cat)$') {
                $sig = Get-AuthenticodeSignature -LiteralPath $target
                if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Thumbprint -ne $signer) {
                    throw "驱动签名验证失败 $name"
                }
            }
        }
        $infs = @(Get-ChildItem -LiteralPath $stage -Filter '*.inf' -File)
        if ($infs.Count -ne $m.count -or @(Get-ChildItem -Force -LiteralPath $stage).Count -ne $names.Count) {
            throw '驱动数量异常。'
        }
        Write-Host '正在补齐 ADSP 固件、传感器配置和扬声器功放预设。'
        foreach ($k in $hashes.Keys) {
            if ($k.StartsWith('firmware/')) {
                $rel = $k.Substring(9)
                Copy-UkeChecked (Join-Path $payload $k) $systemDrivers $rel $hashes[$k] ($rel.StartsWith('uke_sensors/readwrite/'))
            }
        }
        foreach ($k in $packages.Keys) {
            if ($reuse.ContainsKey($k)) { continue }
            $rel = $k.Substring(8).Replace('uke_pen_hidfix/', 'uke_pen/hidfix/')
            Copy-UkeChecked (Join-Path $stage ([IO.Path]::GetFileName($k))) $cache $rel $hashes[$k]
        }
        Copy-UkeChecked (Join-Path $payload $guardKey) $job $guardKey $hashes[$guardKey]
        Register-UkeGuard (Join-Path $job $guardKey)
        Write-Host "正在一次暂存 $($infs.Count) 组驱动，请勿关机。"
        Add-UkeDriverSet $stage
    } finally {
        # Only remove the temporary copies made by this run.
        foreach ($n in $names.Keys) { [IO.File]::Delete((Join-Path $stage $n)) }
        [IO.Directory]::Delete($stage, $false)
    }
    Write-Host '驱动暂存完成，重启后生效。'
    if (Wait-UkeRestart) { Start-UkeRestart }
    else { Write-Host '已保留当前会话，请在方便时手动重启。' }
}

if (([int]$Install.IsPresent + [int]$VerifyFiles.IsPresent + [int]$CheckOnly.IsPresent) -ne 1) {
    throw '请选择 -VerifyFiles、-CheckOnly 或 -Install。'
}
if ($Install -and -not ([Security.Principal.WindowsPrincipal][Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    if ($Elevated) { throw '需要管理员权限。' }
    $arg = '-NoProfile -ExecutionPolicy Bypass -File "' + $PSCommandPath + '" -Install -Elevated'
    $child = Start-Process -FilePath (Join-Path $PSHOME 'powershell.exe') -ArgumentList $arg -Verb RunAs -Wait -PassThru -WindowStyle Normal
    exit $child.ExitCode
}
Assert-UkeDigest $manifest $expectedManifest
$m = Get-Content -Raw -LiteralPath $manifest -Encoding UTF8 | ConvertFrom-Json
$hashes = Get-UkeMap $m.fix
$reuse = Get-UkeMap $m.reuse
$packages = @{}
$allDigests = $hashes + $reuse
foreach ($key in $hashes.Keys) {
    $f = Join-Path $payload $key
    Assert-UkeDigest $f $hashes[$key]
    if ($key.StartsWith('drivers/')) {
        $packages[$key] = $f
        if ($key -match '\.(sys|cat|dll)$' -and (Get-AuthenticodeSignature -LiteralPath $f).SignerCertificate.Thumbprint -ne $signer) {
            throw "驱动签名人异常 $key"
        }
    }
}
Write-Host "已校验 $($hashes.Count) 个修复文件。"
if ($VerifyFiles) {
    $overlay = Get-UkeMap $m.release
    foreach ($key in $overlay.Keys) { Assert-UkeDigest (Join-Path $PSScriptRoot "release_pack/$key") $overlay[$key] }
    Write-Host '修复包和刷写脚本校验通过。'
    return
}
Test-UkePlatform
Assert-UkeDirectory $cache
foreach ($key in $reuse.Keys) {
    if ($key -notmatch '^drivers/GPU/[^/]+\.(dll|json)$') { throw "复用目录异常 $key" }
    $f = Join-Path $cache $key.Substring(8)
    Assert-UkeDigest $f $reuse[$key]
    $packages[$key] = $f
}
Write-Host "原版镜像的 $($reuse.Count) 个图形文件校验通过。"
if ($CheckOnly) { return }
Invoke-UkeInstall
