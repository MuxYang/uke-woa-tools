#requires -Version 5.1
# SPDX-License-Identifier: MIT
param([switch]$RegisterIrisOnly)

$ErrorActionPreference = 'Continue'

$logPath = Join-Path $PSScriptRoot 'UkeBootDriverGuard.log'
function Log([string]$msg) {
    $line = "[{0}] {1}" -f (Get-Date -Format 'yyyy-MM-dd HH:mm:ss'), $msg
    Add-Content -Path $logPath -Value $line -Encoding UTF8 -ErrorAction SilentlyContinue
}

function Get-RegDword([string]$path, [string]$name) {
    try {
        $v = Get-ItemPropertyValue -Path $path -Name $name -ErrorAction Stop
        return [int64]$v
    } catch {
        return $null
    }
}

function Get-UkeNode([string]$id) {
    $matchesFound = @(Get-PnpDevice -PresentOnly -ErrorAction Stop | Where-Object { $_.HardwareID -contains $id })
    if ($matchesFound.Count -eq 1) { return $matchesFound[0] }
}
function Restart-UkeNode([string]$id, [string]$reason) {
    $dev = Get-UkeNode $id
    if (-not $dev -or [int]$dev.ConfigManagerErrorCode -eq 22) { return }
    Log "Restarting $id ($reason)"
    & (Join-Path $env:SystemRoot 'System32\pnputil.exe') /restart-device $dev.InstanceId | Out-Null
    Log "Restart $id rc=$LASTEXITCODE"
}
function Remove-UkeDuplicate([string]$realId, [string]$rootId) {
    $real = Get-UkeNode $realId
    $root = Get-UkeNode $rootId
    if (-not $real -or -not $root -or $real.InstanceId -notlike 'ACPI\*' -or
        $root.InstanceId -notlike 'ROOT\*' -or [int]$real.ConfigManagerErrorCode -eq 22) { return }
    # Only retire an exact duplicate when the ACPI device works or the ROOT node failed.
    if ($real.Status -ne 'OK' -and $root.Status -eq 'OK') { return }
    & (Join-Path $env:SystemRoot 'System32\pnputil.exe') /remove-device $root.InstanceId | Out-Null
    Log "Duplicate $rootId rc=$LASTEXITCODE"
}

function Register-UkeIrisMedia {
    $ErrorActionPreference = 'Stop'
    if (-not [Environment]::Is64BitProcess) { throw '请使用 64 位 Windows PowerShell 安装视频驱动。' }
    $components = @(
        @{ dir = 'System32'; dll = 'WinQcomIrisMft.dll'; view = 'Registry64'; hash = '__MFT64_SHA256__' },
        @{ dir = 'SysWOW64'; dll = 'WinQcomIrisMft_x86.dll'; view = 'Registry32'; hash = '__MFT32_SHA256__' }
    )
    foreach ($part in $components) {
        $dll = Join-Path (Join-Path $env:SystemRoot $part.dir) $part.dll
        if ((Get-FileHash -LiteralPath $dll -Algorithm SHA256).Hash -ne $part.hash) {
            throw "系统中的 $dll 与本包不一致，跳过注册。"
        }
        $sig = Get-AuthenticodeSignature -FilePath $dll
        if ($sig.Status -ne 'Valid' -or $sig.SignerCertificate.Thumbprint -ne '92AE51BC780CD44464D3E5724F36F8E5B3E135DC') {
            throw "视频组件签名校验失败 $dll"
        }
    }
    foreach ($part in $components) {
        $sys = Join-Path $env:SystemRoot $part.dir
        $dll = Join-Path $sys $part.dll
        $proc = Start-Process -FilePath (Join-Path $sys 'regsvr32.exe') -ArgumentList @('/s', ('"' + $dll + '"')) -WindowStyle Hidden -Wait -PassThru
        if ($proc.ExitCode -ne 0) { throw "视频组件注册失败 $dll ($($proc.ExitCode))" }
        $classes = [Microsoft.Win32.RegistryKey]::OpenBaseKey('LocalMachine', $part.view)
        try {
            foreach ($suffix in '01','02') {
                $key = $classes.OpenSubKey("SOFTWARE\Classes\CLSID\{7A85501D-3C14-4F90-B217-5348454E47$suffix}\InprocServer32")
                if (-not $key) { throw "未找到视频组件 $suffix ($($part.view))" }
                try {
                    if ($key.GetValue('') -ne $dll) { throw "视频组件路径不匹配 $dll" }
                } finally { $key.Dispose() }
            }
        } finally { $classes.Dispose() }
    }
}

$irisRoot = 'HKLM:\SOFTWARE\UkeWoA'
$pendingName = 'IrisMftPending2612'
if ($RegisterIrisOnly -or (Get-RegDword $irisRoot $pendingName) -eq 1) {
    try {
        Register-UkeIrisMedia
        Remove-ItemProperty -LiteralPath $irisRoot -Name $pendingName -ErrorAction SilentlyContinue
        Log 'Iris decoder and encoder registered for both architectures.'
        if ($RegisterIrisOnly) { exit 0 }
    } catch {
        Log "Iris registration failed. $($_.Exception.Message)"
        if ($RegisterIrisOnly) { Write-Error $_; exit 1 }
    }
}

# Keep log small
try {
    if ((Test-Path $logPath) -and ((Get-Item $logPath).Length -gt 262144)) {
        Remove-Item $logPath -Force -ErrorAction SilentlyContinue
    }
} catch {}

Log '=== UkeBootDriverGuard start ==='

# 1. Wait up to 25s for uke_soc_arb ArbReady=1
$arbReady = $false
for ($i = 0; $i -lt 50; $i++) {
    $v = Get-RegDword 'HKLM:\SYSTEM\CurrentControlSet\Services\uke_soc_arb\Parameters' 'ArbReady'
    if ($v -eq 1) {
        $arbReady = $true
        break
    }
    Start-Sleep -Milliseconds 500
}
Log "uke_soc_arb ArbReady=$arbReady"
if (-not $arbReady) {
    Restart-UkeNode 'ROOT\UKE_SOC_ARB' 'ArbReady != 1'
    Start-Sleep -Seconds 3
}

# FirstBoot on the original image can create synthetic duplicates.
Remove-UkeDuplicate 'ACPI\UKEA0000' 'ROOT\UKEADSP0'
Remove-UkeDuplicate 'ACPI\UKEI0001' 'ROOT\UKEIR0'
$adspStage = Get-RegDword 'HKLM:\SYSTEM\CurrentControlSet\Services\uke_adsp\Parameters' 'AdspStage'
if ($null -eq $adspStage -or $adspStage -eq 0) {
    Restart-UkeNode 'ACPI\UKEA0000' "AdspStage=$adspStage"
    Start-Sleep -Seconds 4
}
# Never hot-restart the online Wi-Fi, GPU or audio endpoints.
foreach ($id in 'ACPI\QCOM0733','ACPI\UKEV0001','ACPI\UKES0005') {
    $dev = Get-UkeNode $id
    if ($dev -and $dev.Status -ne 'OK') { Restart-UkeNode $id "Status=$($dev.Status)" }
}
$irClk = Get-RegDword 'HKLM:\SYSTEM\CurrentControlSet\Services\uke_ir\Parameters' 'ClocksReady'
if ($irClk -ne 1) { Restart-UkeNode 'ACPI\UKEI0001' "ClocksReady=$irClk" }
$pen = Get-UkeNode 'ACPI\UKEP0001'
if ($pen) {
    $penSt = Get-RegDword ("HKLM:\SYSTEM\CurrentControlSet\Enum\" + $pen.InstanceId + '\Device Parameters') 'PenPanelLastStatus'
    if ($penSt -eq 3221225635 -or $penSt -eq -1073741661) {
        Restart-UkeNode 'ACPI\UKEP0001' 'PenPanelLastStatus=0xC00000A3'
    }
}
Log '=== UkeBootDriverGuard done ==='
