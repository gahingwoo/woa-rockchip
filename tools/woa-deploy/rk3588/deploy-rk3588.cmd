@echo off
rem ---------------------------------------------------------------------------
rem deploy-rk3588.cmd - put Windows 11 24H2 or later onto a disk of an RK3588
rem or RK3588S board, from the RK3588 WinPE stick (docs/install-rk3588.md).
rem
rem It knows nothing of the board: any one with firmware from edk2-rk3588.
rem deploy-windows.cmd is for the RK3576 and RK3566 boards.
rem
rem What it does, stopping at the first thing that is not as expected:
rem   1. the SoC, from the processor name of the firmware's SMBIOS;
rem   2. finds the Windows image: \install.wim, \sources\install.wim (or .esd)
rem      on any volume; asks which edition. ARM64, build 26100 or later;
rem   3. shows every disk (woadisk.exe list) and asks which: eMMC, SD card or
rem      NVMe. Not the stick, no SATA (storahci hangs on this SoC), no USB
rem      drive. A disk with a whole edk2-rk3588 firmware keeps it; one with
rem      parts of a firmware is refused (tools\woadisk\fwlayout.h);
rem   4. wants ERASE typed, then makes an EFI, an MSR and a Windows partition,
rem      from 16 MiB on or behind the firmware's own partition;
rem   5. dism /apply-image, then rk3576-drivers\install.cmd W:\ rk3588 /base: the
rem      disks, buses, Ethernet and USB 2.0. The GPU, the video decoders and the
rem      NPU come after the first start, with install.cmd /online rk3588, which
rem      checks the firmware first and can take them out again. The package is
rem      copied to C:\rockchip-drivers for that;
rem   6. boot files, test signing, and a few settings in the new registry: also
rem      that the first setup does not look for updates (oobe-updates.cmd).
rem
rem Usage:  deploy-rk3588.cmd [/usb]
rem   /usb  shows USB drives as targets too
rem
rem Without a keyboard (AUTODEPLOY.txt, see startnet.cmd): WOA_DEPLOY_INDEX the edition,
rem WOA_DEPLOY_TARGET nvme, sd or emmc (there must be exactly one) or the
rem disk's number, WOA_DEPLOY_CONFIRM=ERASE.
rem For the tests: WOA_DEPLOY_TEST=1 takes WOA_PLAN_CPU as the processor's name
rem and allows virtual disks.
rem
rem WinPE has find.exe, but no findstr.exe, no PowerShell and no wmic.
rem
rem Copyright (c) 2026 Ga Hing Woo ^<gahing@gahingwoo.com^>
rem SPDX-License-Identifier: GPL-2.0-only
rem ---------------------------------------------------------------------------
setlocal enableextensions enabledelayedexpansion
set RC=1
set HERE=%~dp0
set STICK=%~d0
set PKG=%STICK%\rk3576-drivers
set DISKTOOL="%HERE%woadisk.exe"
set LOG=%HERE%deploy.log
set DOPT=
if /i "%~1"=="/usb" set DOPT=/usb
if defined WOA_DEPLOY_TEST set DOPT=%DOPT% /virtual
echo deploy-rk3588, %DATE% %TIME% > "%LOG%"

if not exist %DISKTOOL% (
  echo There is no woadisk.exe beside this file. Use the RK3588 stick.
  goto :fail
)
if not exist "%PKG%\boards\rk3588-base-builds.txt" (
  echo There is no driver package at %PKG%. Use the RK3588 stick.
  goto :fail
)

rem --- 1. the SoC -------------------------------------------------------------
set CPU=
for /f "tokens=2,*" %%a in ('reg query "HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0" /v ProcessorNameString 2^>nul ^| find "ProcessorNameString"') do set "CPU=%%b"
if defined WOA_DEPLOY_TEST set "CPU=%WOA_PLAN_CPU%"
set SOC=
if defined CPU if not "!CPU:RK3588=!"=="!CPU!" set SOC=1
echo cpu=!CPU! >> "%LOG%"
if not defined SOC (
  echo This is not an RK3588 board with firmware from edk2-rk3588: the processor
  echo is "!CPU!". For the RK3576 and RK3566 boards there is another stick.
  goto :fail
)
for %%L in (S W) do (
  if exist %%L:\ (
    echo Drive letter %%L: is in use. Restart the board from the stick and try again.
    goto :fail
  )
)

rem --- 2. the Windows image ---------------------------------------------------
set WIM=
for %%d in (C D E F G H I J K L M N O P Q R T U V Y Z) do (
  for %%f in ("%%d:\install.wim" "%%d:\sources\install.wim" "%%d:\install.esd" "%%d:\sources\install.esd") do (
    if not defined WIM if exist %%f set WIM=%%~f
  )
)
if not defined WIM (
  echo There is no install.wim or install.esd on the stick.
  echo Copy sources\install.wim out of a Windows 11 ARM64 ISO, version 24H2 or
  echo later, onto the partition WINDOWS of the stick. The ISO itself is not enough.
  goto :fail
)
echo.
echo Windows image: %WIM%
dism /English /Get-ImageInfo /ImageFile:"%WIM%" > "%TEMP%\img.txt" 2>&1 || (
  type "%TEMP%\img.txt"
  echo DISM cannot read this file. Copy it onto the stick again.
  goto :fail
)
type "%TEMP%\img.txt"
echo.
if defined WOA_DEPLOY_INDEX (
  set IDX=%WOA_DEPLOY_INDEX%
  echo Index %WOA_DEPLOY_INDEX%, from WOA_DEPLOY_INDEX.
) else (
  set IDX=
  set /p IDX=Which edition? Type its index:
)
if not defined IDX goto :stopped
dism /English /Get-ImageInfo /ImageFile:"%WIM%" /Index:%IDX% > "%TEMP%\img.txt" 2>&1 || (
  echo There is no index %IDX% in this image.
  goto :fail
)
type "%TEMP%\img.txt" >> "%LOG%"
set ARCH=
for /f "tokens=2 delims=:" %%a in ('type "%TEMP%\img.txt" ^| find /i "Architecture"') do for %%b in (%%a) do set ARCH=%%b
if /i not "%ARCH%"=="arm64" (
  echo This Windows is for "%ARCH%", not for ARM64. The board needs an ARM64 image.
  goto :fail
)
rem "Version : 10.0.26100": the fifth token, split at dots and spaces.
set BUILD=
for /f "tokens=5 delims=. " %%v in ('type "%TEMP%\img.txt" ^| find /i "Version :"') do if not defined BUILD set BUILD=%%v
set BNUM=0
if defined BUILD set /a BNUM=%BUILD% 2>nul
if %BNUM% LSS 26100 (
  echo This is Windows build %BNUM%. Use Windows 11 24H2 ^(26100^) or later: on
  echo older ones the USB 2.0 ports of the RK3588 do not work.
  goto :fail
)
echo Windows build %BNUM%, %ARCH%.

rem --- 3. the disk --------------------------------------------------------------
rem Not the stick, nor the disk the image is on.
set DOPT=%DOPT% /not %STICK% /not %WIM:~0,2%
echo.
echo Disks:
%DISKTOOL% list %DOPT% > "%TEMP%\disks.txt"
set NONE=%errorlevel%
type "%TEMP%\disks.txt"
type "%TEMP%\disks.txt" >> "%LOG%"
echo.
if not "%NONE%"=="0" (
  echo Windows can go on none of them.
  echo An NVMe drive is missing? Look at "NVMe in Windows" in the firmware setup.
  goto :fail
)
set DISK=
if defined WOA_DEPLOY_TARGET (
  set DISK=%WOA_DEPLOY_TARGET%
  for %%t in (nvme sd emmc usb virtual) do if /i "%WOA_DEPLOY_TARGET%"=="%%t" (
    set DISK=
    for /f %%n in ('"%DISKTOOL% find %%t %DOPT%"') do set DISK=%%n
  )
  if not defined DISK (
    echo There is not exactly one disk of the kind %WOA_DEPLOY_TARGET%.
    goto :fail
  )
  echo Disk !DISK!, from WOA_DEPLOY_TARGET.
) else (
  set /p DISK=Install Windows on which disk? Type its number:
)
if not defined DISK goto :stopped
%DISKTOOL% check %DISK% %DOPT% > "%TEMP%\disk.txt"
if errorlevel 1 (
  type "%TEMP%\disk.txt"
  goto :fail
)
set DID=
set DBUS=
set DFW=
set DNAME=
for /f "usebackq tokens=1,* delims==" %%a in ("%TEMP%\disk.txt") do (
  if "%%a"=="id" set DID=%%b
  if "%%a"=="bus" set DBUS=%%b
  if "%%a"=="fw" set DFW=%%b
  if "%%a"=="name" set DNAME=%%b
)
if not defined DID goto :fail
type "%TEMP%\disk.txt" >> "%LOG%"

rem --- 4. confirm, partitions ----------------------------------------------------
echo.
echo ==========================================================================
echo  EVERYTHING on this disk will be erased:
echo.
echo    disk %DISK%: %DNAME%
echo.
if "%DFW%"=="uefi" (
  echo  The UEFI firmware on it stays.
) else if "%DFW%"=="loader" (
  echo  It starts another system ^(Linux, Android^). That boot loader goes too.
) else (
  echo  There is no firmware on it.
)
echo ==========================================================================
if /i "%WOA_DEPLOY_CONFIRM%"=="ERASE" (
  set OK=ERASE
  echo ERASE, from WOA_DEPLOY_CONFIRM.
) else (
  set OK=
  set /p OK=Type ERASE to go on, anything else to stop:
)
if not "%OK%"=="ERASE" goto :stopped
set CHANGED=1
echo Making the partitions.
%DISKTOOL% prepare %DISK% %DID% %DOPT% > "%TEMP%\prep.txt"
set E=%errorlevel%
type "%TEMP%\prep.txt"
type "%TEMP%\prep.txt" >> "%LOG%"
if not "%E%"=="0" goto :fail
> "%TEMP%\dp.txt" (
  echo select volume S
  echo format quick fs=fat32 label=System
  echo select volume W
  echo format quick fs=ntfs label=Windows
)
diskpart /s "%TEMP%\dp.txt" >> "%LOG%" 2>&1 || goto :faillog
echo ok > S:\woa.tmp
echo ok > W:\woa.tmp
if not exist S:\woa.tmp goto :faillog
if not exist W:\woa.tmp goto :faillog
del S:\woa.tmp W:\woa.tmp

rem --- 5. Windows and its drivers --------------------------------------------------
echo Copying Windows onto the disk. This takes 5 to 40 minutes.
mkdir W:\woa-scratch
dism /English /Apply-Image /ImageFile:"%WIM%" /Index:%IDX% /ApplyDir:W:\ /ScratchDir:W:\woa-scratch
if errorlevel 1 (
  echo DISM could not write the image. A bad stick or an incomplete image file is
  echo the usual reason: copy the file again, or use another stick.
  copy /y %WINDIR%\Logs\DISM\dism.log "%HERE%dism.log" >nul 2>&1
  goto :fail
)
rmdir /s /q W:\woa-scratch
echo Adding the drivers.
call "%PKG%\install.cmd" W:\ rk3588 /base > "%TEMP%\drv.txt" 2>&1
set E=%errorlevel%
type "%TEMP%\drv.txt"
type "%TEMP%\drv.txt" >> "%LOG%"
if not "%E%"=="0" goto :fail
xcopy "%PKG%" W:\rockchip-drivers\ /e /q /h /y >> "%LOG%" 2>&1 || goto :faillog

rem --- 6. boot files and settings --------------------------------------------------
echo Writing the boot files.
bcdboot W:\Windows /s S: /f UEFI >> "%LOG%" 2>&1
if errorlevel 1 (
  rem A Windows newer than this WinPE: its own program knows its files.
  W:\Windows\System32\bcdboot.exe W:\Windows /s S: /f UEFI >> "%LOG%" 2>&1 || goto :faillog
)
bcdedit /store S:\EFI\Microsoft\Boot\BCD /set {default} testsigning on >> "%LOG%" 2>&1 || goto :faillog
if not exist S:\EFI\Boot\bootaa64.efi (
  mkdir S:\EFI\Boot 2>nul
  copy /y S:\EFI\Microsoft\Boot\bootmgfw.efi S:\EFI\Boot\bootaa64.efi >> "%LOG%" 2>&1 || goto :faillog
)

reg load HKLM\WOASYS W:\Windows\System32\config\SYSTEM >> "%LOG%" 2>&1 || goto :faillog
set CC=HKLM\WOASYS\ControlSet001
rem eMMC and SD card: sdstor, the inbox driver of the disk, starts on demand in
rem an image; Windows Setup would make it a boot driver. The same for the SD
rem controller. sdbus has the eMMC's compatible ID and cannot drive it.
for %%s in (sdstor dwcmshc dwcsdhc) do reg query %CC%\Services\%%s >nul 2>&1 && reg add %CC%\Services\%%s /v Start /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
reg add %CC%\Services\sdbus /v Start /t REG_DWORD /d 4 /f >> "%LOG%" 2>&1
rem No hibernation and no Fast Startup: a shutdown hangs or crashes with them.
reg add %CC%\Control\Power /v HibernateEnabled /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
reg add %CC%\Control\Power /v HibernateEnabledDefault /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
reg add "%CC%\Control\Session Manager\Power" /v HiberbootEnabled /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
reg add "%CC%\Control\Session Manager" /v PowerSimulateHiberBugcheck /t REG_DWORD /d 0x40 /f >> "%LOG%" 2>&1
rem The hardware clock holds UTC, as Linux keeps it.
reg add %CC%\Control\TimeZoneInformation /v RealTimeIsUniversal /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
rem A blue screen stays, with its numbers: for a board nobody here has.
reg add %CC%\Control\CrashControl /v AutoReboot /t REG_DWORD /d 0 /f >> "%LOG%" 2>&1
reg add %CC%\Control\CrashControl /v DisplayParameters /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
rem What the start from this disk needs, as it is now.
set BAD=
if /i "%DBUS%"=="NVMe" call :starts rk3xnvme11 0x0
if /i "%DBUS%"=="NVMe" call :starts stornvme 0x4
if /i "%DBUS%"=="eMMC" call :starts dwcsdhc 0x0
if /i "%DBUS%"=="SD card" call :starts dwcmshc 0x0
if /i "%DBUS%"=="SD card" call :starts rk3xgpio 0x0
if not "%DBUS%"=="NVMe" call :starts sdstor 0x0
reg unload HKLM\WOASYS >> "%LOG%" 2>&1
if defined BAD goto :fail

reg load HKLM\WOAOFF W:\Windows\System32\config\SOFTWARE >> "%LOG%" 2>&1 || goto :faillog
rem The first setup can be finished without a network.
reg add HKLM\WOAOFF\Microsoft\Windows\CurrentVersion\OOBE /v BypassNRO /t REG_DWORD /d 1 /f >> "%LOG%" 2>&1
rem And it does not look for updates; the first sign-in takes that back.
call "%HERE%oobe-updates.cmd" HKLM\WOAOFF W:\Windows >> "%LOG%" 2>&1 || echo Windows may look for updates in its first setup. That takes longer and does no harm.
reg unload HKLM\WOAOFF >> "%LOG%" 2>&1

%DISKTOOL% finish %DISK% >> "%LOG%" 2>&1 || goto :faillog

echo.
echo DONE. Windows build %BNUM% is on disk %DISK%: %DNAME%.
echo.
echo 1. Type  wpeutil shutdown  and take the stick out.
echo 2. Switch the board on. If it does not start Windows, press Esc and choose
echo    the disk in the Boot Manager.
echo 3. After the first setup of Windows, in a Command Prompt opened as
echo    administrator, with a network:  C:\rockchip-drivers\install.cmd /online rk3588
echo.
set RC=0
goto :end

:starts
rem %1 a service, %2 the Start value it needs
set V=missing
for /f "tokens=3" %%v in ('reg query %CC%\Services\%1 /v Start 2^>nul ^| find "Start"') do set V=%%v
echo %1 Start %V%, needs %2 >> "%LOG%"
if /i not "%V%"=="%2" (
  echo The driver %1 is not set up as Windows needs it ^(Start %V%, not %2^).
  set BAD=1
)
exit /b 0

:faillog
type "%LOG%"
:fail
echo.
if defined CHANGED (
  echo It did not finish: there is no Windows on disk %DISK% now. Run this again.
) else (
  echo Nothing was changed.
)
echo Log: %LOG%
goto :end
:stopped
echo.
echo Stopped. Nothing was changed.
:end
rem 1 when there is no new Windows, for startnet.cmd.
endlocal & exit /b %RC%
