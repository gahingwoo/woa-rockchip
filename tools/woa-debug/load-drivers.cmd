@echo off
rem load-drivers.cmd <stick> - in WinPE: load the drivers that are not in the
rem image (touch screen, network, I2C). drvload.txt has a line per ACPI ID:
rem   <ID> <first build> <last build> <INF on the stick>
rem Only devices this board has are looked at. Storage is in the image.
rem SPDX-License-Identifier: GPL-2.0-only
setlocal
if not exist "%~1\woa-debug\drvload.txt" exit /b 0
set B=
for /f "tokens=3" %%v in ('reg query "HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion" /v CurrentBuildNumber 2^>nul ^| find "CurrentBuildNumber"') do set B=%%v
if not defined B exit /b 1
for /f "usebackq tokens=1-3,*" %%a in ("%~1\woa-debug\drvload.txt") do if %B% GEQ %%b if %B% LEQ %%c (
  reg query "HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\%%a" >nul 2>&1 && if exist "%~1\%%d" drvload "%~1\%%d"
)
exit /b 0
