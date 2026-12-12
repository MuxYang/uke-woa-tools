#requires -Version 5.1
# SPDX-License-Identifier: MIT
$ErrorActionPreference = 'Stop'
if ($env:PROCESSOR_ARCHITECTURE -ne 'ARM64') { throw '请在平板 Windows 中运行。' }
$ids = [ordered]@{
    uke_soc_arb = @('ROOT\UKE_SOC_ARB','ACPI\UKEARB00')
    uke_adsp    = @('ACPI\UKEA0000','ROOT\UKEADSP0')
    uke_audio   = @('ACPI\UKEA0001','ROOT\UKEAUDIO0')
    uke_sensors = @('ACPI\UKES0005','ROOT\UKESENSORS0')
}
$nodes = @(Get-PnpDevice -PresentOnly)
$bindings = @(Get-CimInstance -ClassName Win32_PnPSignedDriver)
$devices = [ordered]@{}
foreach ($name in $ids.Keys) {
    $group = @()
    foreach ($node in $nodes) {
        if (@($node.HardwareID | Where-Object { $ids[$name] -contains $_ }).Count -eq 0) { continue }
        $pkg = @($bindings | Where-Object { $_.DeviceID -eq $node.InstanceId })
        $group += [ordered]@{state=$node.Status; problem=[int]$node.ConfigManagerErrorCode; version=$pkg[0].DriverVersion; inf=$pkg[0].InfName}
    }
    $devices[$name] = $group
}
function Get-UkeValues([string]$Service,[string[]]$Fields) {
    $values = Get-ItemProperty -LiteralPath "HKLM:\SYSTEM\CurrentControlSet\Services\$Service\Parameters" -ErrorAction SilentlyContinue
    $out = [ordered]@{}
    foreach ($key in $Fields) {
        $v = $values.$key
        if ($null -ne $v) { $out[$key] = ([long]$v -band 4294967295L) }
    }
    return $out
}
$fw = Join-Path $env:SystemRoot 'System32\drivers\uke_audio\fs19xx.fsm'
$oldFw = if (Test-Path -LiteralPath $fw) { (Get-FileHash -LiteralPath $fw -Algorithm SHA256).Hash } else { 'missing' }
function Get-UkeSnapshot {
    [ordered]@{
        arb = Get-UkeValues 'uke_soc_arb' ('ArbReady','ActiveClients')
        adsp = Get-UkeValues 'uke_adsp' ('AdspStage','AdspLastError','AdspArbStatus','AdspArbFailStep','AdspArbResult','AdspSlaveKernel','AdspApmSpfReady','AdspApmSpfStatus','AdspGlinkVerAgreed','AdspChannelUpMask','AdspUserPdFatal','AdspIpccWakeCount','AdspIpccProviderOnline')
        audio = Get-UkeValues 'uke_audio' ('HwInitStage','LastError','ArbRetryCount','ArbLastRetryStatus','AdspReady','PresetLoaded','AmpFoundMask','AmpPllLockedMask','AmpStartedMask','AmpLastReadyMask','AmpLastStartStatus','AmpRecoveryCount','AmpsPowered','AudioSmmuOk','PlayGraphOpen','PlayGraphStarts','PlayGraphStops','PlayDoneCount','PlayBuffersSent','PlaySubmitFailures','StreamReceiveTimeouts','VolumePercent','Muted','LastArOpcode','LastArStatus','PrmVoted')
    }
}
$report = [ordered]@{ devices=$devices; presetSHA256=$oldFw; before=Get-UkeSnapshot }
Write-Host '请让扬声器播放音乐 8 秒。此检查只读取驱动状态，不录音。'
Start-Sleep -Seconds 8
$report.after = Get-UkeSnapshot
$file = Join-Path ([Environment]::GetFolderPath('DesktopDirectory')) ('UkeAudio-' + (Get-Date -Format 'yyyyMMdd-HHmmss') + '.json')
$report | ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $file -Encoding UTF8
Write-Host "已写入 $file"
Write-Host "ADSP 阶段 $($report.after.adsp.AdspStage)，预设 $($report.after.audio.PresetLoaded)，功放 $($report.after.audio.AmpFoundMask)，最近就绪掩码 $($report.after.audio.AmpLastReadyMask)，完成帧 $($report.before.audio.PlayDoneCount) → $($report.after.audio.PlayDoneCount)"
