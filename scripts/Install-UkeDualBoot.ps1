# SPDX-License-Identifier: MIT
# Install UkeBootSwitch + UkePadHub and register a SYSTEM startup task that marks
# the active Windows A/B boot slot as Successful=1 so Qualcomm ABL never rolls back.
param(
    [string]$BinDir = (Join-Path $PSScriptRoot '..\out\arm64'),
    [string]$InstallDir = 'C:\Program Files\UkeWoA'
)

$ErrorActionPreference = 'Stop'

New-Item -ItemType Directory -Force -Path $InstallDir | Out-Null
foreach ($exe in @('UkeBootSwitch.exe', 'UkePadHub.exe')) {
    $src = Join-Path $BinDir $exe
    if (Test-Path $src) {
        Copy-Item -Force $src (Join-Path $InstallDir $exe)
        Write-Host "Installed $exe -> $InstallDir"
    }
}

$switchExe = Join-Path $InstallDir 'UkeBootSwitch.exe'
if (-not (Test-Path $switchExe)) {
    throw "Missing $switchExe"
}

$taskName = 'UkeMarkBootSlotSuccessful'
$action = New-ScheduledTaskAction -Execute $switchExe -Argument 'mark-successful'
$trigger = New-ScheduledTaskTrigger -AtStartup
$principal = New-ScheduledTaskPrincipal -UserId 'NT AUTHORITY\SYSTEM' -LogonType ServiceAccount -RunLevel Highest
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable
Register-ScheduledTask -TaskName $taskName -Action $action -Trigger $trigger -Principal $principal -Settings $settings -Force | Out-Null

# Create Desktop shortcut for one-click Reboot to Android (Slot A)
$desktop = [Environment]::GetFolderPath('CommonDesktopDirectory')
$lnkPath = Join-Path $desktop 'Reboot to Android.lnk'
$shell = New-Object -ComObject WScript.Shell
$sc = $shell.CreateShortcut($lnkPath)
$sc.TargetPath = $switchExe
$sc.Arguments = 'switch-a --reboot'
$sc.WorkingDirectory = $InstallDir
$sc.Description = 'Switch UFS A/B active slot to A (Android) and reboot'
$sc.Save()

# Set RunAsAdministrator flag (byte 0x15 bit 0x20) on the .lnk so double-click prompts UAC cleanly
$bytes = [System.IO.File]::ReadAllBytes($lnkPath)
$bytes[0x15] = $bytes[0x15] -bor 0x20
[System.IO.File]::WriteAllBytes($lnkPath, $bytes)

Write-Host "Registered startup task '$taskName' and created shortcut '$lnkPath'."
& $switchExe status
