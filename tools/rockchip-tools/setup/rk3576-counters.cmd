@echo off
rem rk3576-counters.cmd - what the task "Rockchip Tools\Performance counters" runs at
rem every start, as SYSTEM: does rk3576-counters.ps1 have anything to do?
rem
rem Most starts it has not. Windows PowerShell costs seconds of processor time
rem and tens of MB while the desktop comes up on a small board; the few
rem registry reads here cost next to nothing. It starts the script when one of
rem these is so, and in every case it does not understand:
rem   - a driver's manifest is not the one registered last time, or its
rem     registration is gone, or the driver of a registered one is gone;
rem   - an NPU has no UserAccess value;
rem   - an earlier version left its state in WOW6432Node.
rem
rem   rk3576-counters.cmd          as the task runs it
rem   rk3576-counters.cmd /check   only say it: exit 0 nothing to do, 1 work
rem
rem Copyright (c) 2026 Ga Hing Woo ^<gahing@gahingwoo.com^>
rem SPDX-License-Identifier: GPL-2.0-only
setlocal enableextensions disabledelayedexpansion
set "REG=%SystemRoot%\System32\reg.exe"
set "STATE=HKLM\SOFTWARE\RK3576\Counters"
set "V2=HKLM\SOFTWARE\Microsoft\Windows NT\CurrentVersion\Perflib\_V2Providers"

"%REG%" query "HKLM\SOFTWARE\WOW6432Node\RK3576\Counters" >nul 2>&1 && goto :work
for %%s in (rknpu maliwddm) do call :driver %%s || goto :work
for %%h in (RKCP3576 RKCP3588) do call :npu %%h || goto :work
echo counters: nothing to do
exit /b 0

:work
echo counters: something changed
if /i "%~1"=="/check" exit /b 1
powershell.exe -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0rk3576-counters.ps1"
exit /b %errorlevel%

rem --- 0: the driver %1 needs nothing, 1: it does
:driver
set "IMAGE="
set "MAN="
set "GUID="
for /f "tokens=2,*" %%a in ('call "%REG%" query "HKLM\SYSTEM\CurrentControlSet\Services\%1" /v ImagePath 2^>nul ^| find "REG_"') do set "IMAGE=%%b"
for /f "tokens=2,*" %%a in ('call "%REG%" query "%STATE%" /v %1 2^>nul ^| find "REG_"') do set "MAN=%%b"
for /f "tokens=2,*" %%a in ('call "%REG%" query "%STATE%" /v %1Guid 2^>nul ^| find "REG_"') do set "GUID=%%b"
if not defined IMAGE (
  if defined MAN exit /b 1
  if defined GUID exit /b 1
  exit /b 0
)
if /i "%IMAGE:~0,11%"=="\SystemRoot" set "IMAGE=%SystemRoot%%IMAGE:~11%"
if "%IMAGE:~0,4%"=="\??\" set "IMAGE=%IMAGE:~4%"
if not "%IMAGE:~1,1%"==":" set "IMAGE=%SystemRoot%\%IMAGE%"
for %%I in ("%IMAGE%") do set "NOW=%%~dpI%1.man"
if not exist "%NOW%" (
  if defined MAN exit /b 1
  exit /b 0
)
if /i not "%NOW%"=="%MAN%" exit /b 1
if not defined GUID exit /b 1
"%REG%" query "%V2%\%GUID%" >nul 2>&1 || exit /b 1
exit /b 0

rem --- 0: every NPU of the ID %1 has a UserAccess value (or there is none)
:npu
set "ENUM=HKLM\SYSTEM\CurrentControlSet\Enum\ACPI\%1"
set "FULL=HKEY_LOCAL_MACHINE\SYSTEM\CurrentControlSet\Enum\ACPI\%1"
for /f "delims=" %%k in ('call "%REG%" query "%ENUM%" 2^>nul ^| find "HKEY_"') do if /i not "%%k"=="%FULL%" (
  "%REG%" query "%%k\Device Parameters" /v UserAccess >nul 2>&1 || exit /b 1
)
exit /b 0
