@echo off
rem Starts Shrink-ForArmbian.ps1 next to this file. Run as administrator.
rem All arguments are passed on, for example: shrink-for-armbian.cmd -Check
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0Shrink-ForArmbian.ps1" %*
exit /b %ERRORLEVEL%
