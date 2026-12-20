@echo off
setlocal
set "PSModulePath="
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0scripts\check.ps1"
set "rc=%errorlevel%"
pause
exit /b %rc%
