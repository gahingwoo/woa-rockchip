@echo off
rem rockchip-firmware-update.cmd - update the board's UEFI firmware (README.md)
rem Asks for administrator rights and runs the .ps1 beside it.
rem SPDX-License-Identifier: GPL-2.0-only
setlocal
fltmc >nul 2>&1
if errorlevel 1 (
  if "%~1"=="" (powershell.exe -NoProfile -Command "Start-Process -FilePath '%~f0' -Verb RunAs") else (powershell.exe -NoProfile -Command "Start-Process -FilePath '%~f0' -ArgumentList '%*' -Verb RunAs")
  exit /b
)
powershell.exe -NoProfile -ExecutionPolicy Bypass -File "%~dp0rockchip-firmware-update.ps1" %*
set RC=%ERRORLEVEL%
pause
exit /b %RC%
