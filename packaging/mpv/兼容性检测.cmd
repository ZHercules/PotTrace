@echo off
setlocal
set "PSModulePath="
if "%~1"=="" goto pick
powershell.exe -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Manage.ps1" -Language zh-CN -Action Diagnose -MpvDirectory "%~1"
goto done
:pick
powershell.exe -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Manage.ps1" -Language zh-CN -Action Diagnose
:done
set "result=%errorlevel%"
pause
exit /b %result%
