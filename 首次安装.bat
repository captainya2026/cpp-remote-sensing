@echo off
setlocal
set "PSModulePath="
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0scripts\setup.ps1"
set "rc=%errorlevel%"
pause
exit /b %rc%
