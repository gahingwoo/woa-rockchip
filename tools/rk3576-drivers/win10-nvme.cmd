@echo off
rem win10-nvme.cmd W:\ [board] - after the drivers went into an image that
rem is not running (DISM /Add-Driver from WinPE: install.cmd W:\, Maskrom
rem Studio), make its NVMe controller take rk3xnvme instead of stornvme:
rem Windows 10 on the RK3576 boards, and with board tspi4m or rk3588 Windows 11
rem on the RK3588 (rk3xnvme11). It works on a mounted WinPE image too.
rem
rem stornvme.inf matches PCI\CC_010802 like rk3xnvme.inf does, and an inbox
rem driver outranks a test-signed one whatever the ID, so Plug and Play would
rem pick stornvme, which faults on the RK3576 under Windows 10 (bugcheck 0x7E).
rem This deletes the value stornvme.inf under
rem DriverDatabase\DeviceIds\PCI\CC_010802 in the image's DRIVERS and SYSTEM
rem hives. The stornvme service is left as it is.
rem
rem Boards tspi4m and rk3588: stornvme hangs Windows on the RK3588, so its service is
rem disabled too (Start 4). To undo that: Start 0 in
rem HKLM\SYSTEM\CurrentControlSet\Services\stornvme.
rem
rem Any other board on Windows 11 (build 22000 and later): does nothing,
rem stornvme works there. Exit 0: done or nothing to do; 1: the
rem image would boot its NVMe drive with stornvme; 2: usage.
rem
rem Copyright (c) 2026 Ga Hing Woo ^<gahing@gahingwoo.com^>
rem SPDX-License-Identifier: GPL-2.0-only
setlocal enableextensions
set T=%~1
if "%T%"=="" (
  echo Usage: win10-nvme.cmd W:\ [board]
  exit /b 2
)
if "%T:~-1%"=="\" set T=%T:~0,-1%
if not exist "%T%\Windows\System32\config\DRIVERS" (
  echo No Windows at %T%\ ^(no %T%\Windows\System32\config\DRIVERS^).
  exit /b 2
)
set BUILD=
reg load HKLM\RKNVMESW "%T%\Windows\System32\config\SOFTWARE" >nul 2>&1
if not errorlevel 1 (
  for /f "tokens=3" %%v in ('reg query "HKLM\RKNVMESW\Microsoft\Windows NT\CurrentVersion" /v CurrentBuildNumber 2^>nul ^| find "CurrentBuildNumber"') do set BUILD=%%v
  reg unload HKLM\RKNVMESW >nul 2>&1
)
if "%BUILD%"=="" (
  echo Could not read the Windows build of %T%\.
  exit /b 1
)
set R88=
for %%b in (tspi4m rk3588) do if /i "%~2"=="%%b" set R88=1
if %BUILD% GEQ 22000 if not defined R88 (
  echo Windows build %BUILD%: stornvme stays the NVMe driver.
  exit /b 0
)
rem Windows has two driver databases: the DRIVERS hive, and the SYSTEM hive
rem with the drivers needed at boot. Which one lists NVMe differs by build
rem (26300 and WinPE: SYSTEM), so stornvme.inf goes from both.
set E=0
set OEM=
set K=HKLM\RKNVMEDB\DriverDatabase\DeviceIds\PCI\CC_010802
for %%H in (DRIVERS SYSTEM) do call :db %%H
if not defined OEM (
  echo No added driver is registered for PCI\CC_010802: rk3xnvme is not in the image.
  set E=1
)
rem Without our driver in the image stornvme stays enabled: E is 1 already.
if not defined R88 exit /b %E%
if not "%E%"=="0" exit /b %E%
reg load HKLM\RKNVMESY "%T%\Windows\System32\config\SYSTEM" >nul 2>&1 || (
  echo Could not load the SYSTEM hive of %T%\.
  exit /b 1
)
set S=HKLM\RKNVMESY\ControlSet001\Services\stornvme
reg query "%S%" >nul 2>&1
if errorlevel 1 (
  echo The image has no stornvme service.
) else (
  reg delete "%S%\StartOverride" /f >nul 2>&1
  reg add "%S%" /v Start /t REG_DWORD /d 4 /f >nul 2>&1
  if errorlevel 1 (
    echo Could not disable the stornvme service.
    set E=1
  ) else (
    echo Disabled the stornvme service: it hangs Windows on the RK3588.
  )
)
reg unload HKLM\RKNVMESY >nul 2>&1
exit /b %E%

:db
rem %1 = the hive, a file in System32\config.
reg load HKLM\RKNVMEDB "%T%\Windows\System32\config\%1" >nul 2>&1 || (
  echo Could not load the %1 hive of %T%\.
  set E=1
  exit /b
)
reg query "%K%" 2>nul | find /i "oem" >nul && set OEM=1
reg query "%K%" /v stornvme.inf >nul 2>&1
if errorlevel 1 (
  echo %1 hive: no stornvme.inf for PCI\CC_010802.
  goto :dbdone
)
reg delete "%K%" /v stornvme.inf /f >nul 2>&1
rem Only SYSTEM may write there. WinPE runs as SYSTEM; on a PC a task does it.
reg query "%K%" /v stornvme.inf >nul 2>&1 && if exist "%SystemRoot%\System32\schtasks.exe" (
  schtasks /create /tn rk3xnvme-db /ru SYSTEM /sc once /st 00:00 /f /tr "reg delete %K% /v stornvme.inf /f" >nul 2>&1
  schtasks /run /tn rk3xnvme-db >nul 2>&1
  ping -n 8 127.0.0.1 >nul
  schtasks /delete /tn rk3xnvme-db /f >nul 2>&1
)
reg query "%K%" /v stornvme.inf >nul 2>&1
if errorlevel 1 (
  echo %1 hive: removed stornvme.inf for PCI\CC_010802, the NVMe drive takes rk3xnvme.
) else (
  echo %1 hive: could not remove stornvme.inf for PCI\CC_010802.
  set E=1
)
:dbdone
reg unload HKLM\RKNVMEDB >nul 2>&1
exit /b
