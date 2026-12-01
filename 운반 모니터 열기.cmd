@echo off
setlocal
powershell.exe -NoLogo -NoProfile -ExecutionPolicy Bypass -File "%~dp0Tools\transport\open-monitor.ps1"
if errorlevel 1 (
    echo Monitor could not be opened. See Saved\transport-monitor-launch.log.
    pause
    exit /b 1
)
exit /b 0
