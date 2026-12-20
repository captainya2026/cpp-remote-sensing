@echo off
setlocal
set "PSModulePath="
cd /d "%~dp0"
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File "%~dp0scripts\start.ps1"
set "rc=%errorlevel%"
if not "%rc%"=="0" pause
exit /b %rc%
