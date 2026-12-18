@echo off
setlocal
set "PSModulePath="
if not "%~1"=="" goto cli
powershell.exe -NoProfile -STA -ExecutionPolicy Bypass -File "%~dp0Manage.ps1" -Action Manage
goto done
:cli
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Install.ps1" %*
:done
set "result=%ERRORLEVEL%"
pause
exit /b %result%
