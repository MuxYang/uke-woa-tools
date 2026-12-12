@echo off
setlocal DisableDelayedExpansion
set "ps=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if exist "%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe" set "ps=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
"%ps%" -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install-UkeReleaseFix.ps1" -Install
set "rc=%errorlevel%"
if "%rc%"=="0" exit /b 0
echo Installation failed or was cancelled. Exit code %rc%.
pause
exit /b %rc%
