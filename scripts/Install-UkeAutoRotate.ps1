# SPDX-License-Identifier: MIT
param(
    [string] $BinaryPath = (Join-Path $PSScriptRoot 'out\arm64\UkeAutoRotate.exe'),
    [Parameter(Mandatory)] [ValidatePattern('^[0-9a-fA-F]{64}$')] [string] $ExpectedSha256
)

$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $BinaryPath).Path
$hash = (Get-FileHash -LiteralPath $source -Algorithm SHA256).Hash
if ($hash -ne $ExpectedSha256) { throw 'UkeAutoRotate SHA-256 mismatch' }

$destinationDir = Join-Path $env:ProgramFiles 'Xiaomi Pad 7 WoA'
$null = New-Item -ItemType Directory -Path $destinationDir -Force
$destination = Join-Path $destinationDir ('UkeAutoRotate-' + $hash.Substring(0, 8).ToLowerInvariant() + '.exe')
if (!(Test-Path -LiteralPath $destination)) { Copy-Item -LiteralPath $source -Destination $destination }
if ((Get-FileHash -LiteralPath $destination -Algorithm SHA256).Hash -ne $hash) {
    throw 'Installed UkeAutoRotate binary does not match'
}

$account = (Get-CimInstance Win32_ComputerSystem).UserName
if (!$account) { throw 'An interactive console user is required' }
$taskName = 'Xiaomi Pad 7 Auto Rotation'
$description = 'Xiaomi Pad 7 WoA desktop rotation from the built-in orientation sensor'
$existing = Get-ScheduledTask -TaskName $taskName -ErrorAction SilentlyContinue
if ($existing -and $existing.Description -ne $description) { throw 'A different task uses the requested name' }

$command = '& ''{0}''; exit $LASTEXITCODE' -f $destination.Replace("'", "''")
$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
$arguments = '-NoProfile -NonInteractive -WindowStyle Hidden -EncodedCommand ' + $encoded
$action = New-ScheduledTaskAction -Execute "$PSHOME\powershell.exe" -Argument $arguments
$principal = New-ScheduledTaskPrincipal -UserId $account -LogonType Interactive -RunLevel Limited
$trigger = New-ScheduledTaskTrigger -AtLogOn -User $account
$settings = New-ScheduledTaskSettingsSet -ExecutionTimeLimit ([TimeSpan]::Zero) -MultipleInstances IgnoreNew `
    -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries -StartWhenAvailable `
    -RestartCount 3 -RestartInterval (New-TimeSpan -Minutes 1)

if ($existing -and $existing.State -eq 'Running' -and $existing.Actions.Argument -eq $arguments) {
    [pscustomobject]@{ TaskName = $taskName; State = 'Running'; Binary = $destination; Sha256 = $hash }
    return
}

$previousXml = if ($existing) { Export-ScheduledTask -TaskName $taskName }
$registered = $false
try {
    if ($existing -and $existing.State -eq 'Running') { Stop-ScheduledTask -TaskName $taskName }
    $null = Register-ScheduledTask -TaskName $taskName -Description $description -Action $action `
        -Principal $principal -Trigger $trigger -Settings $settings -Force
    $registered = $true
    Start-ScheduledTask -TaskName $taskName
    $deadline = (Get-Date).AddSeconds(12)
    do {
        Start-Sleep -Milliseconds 500
        $state = (Get-ScheduledTask -TaskName $taskName).State
        $image = [IO.Path]::GetFileName($destination)
        $running = Get-CimInstance Win32_Process -Filter "Name='$image'" | Where-Object ExecutablePath -eq $destination
    } while (($state -ne 'Running' -or !$running) -and (Get-Date) -lt $deadline)
    if ($state -ne 'Running' -or !$running) { throw 'UkeAutoRotate did not stay running' }
    [pscustomobject]@{ TaskName = $taskName; State = $state; Binary = $destination; Sha256 = $hash; Session = $running.SessionId }
} catch {
    if ($registered) {
        if ((Get-ScheduledTask -TaskName $taskName).State -eq 'Running') { Stop-ScheduledTask -TaskName $taskName }
        if ($previousXml) {
            $null = Register-ScheduledTask -TaskName $taskName -Xml $previousXml -Force
        } else {
            Unregister-ScheduledTask -TaskName $taskName -Confirm:$false
        }
    }
    if ($existing -and $existing.State -eq 'Running') { Start-ScheduledTask -TaskName $taskName }
    throw
}
