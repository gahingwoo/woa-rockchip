@echo off
rem install.cmd - install the RK3576 Windows driver package for one board.
rem
rem   install.cmd W:\ <board> [/optional]       into a Windows that is not
rem                                             running (applied from WinPE,
rem                                             or a mounted install.wim): DISM
rem   install.cmd /online <board> [/optional]   into this running Windows:
rem                                             install-online.ps1 trusts
rem                                             certs\*.cer, stages the drivers
rem                                             (pnputil /add-driver, never
rem                                             /install) and marks the devices
rem                                             to take them at the next boot;
rem                                             a task checks after that boot
rem                                             that they did (verify-bound.ps1)
rem
rem   install.cmd /online rk3588                any other RK3588 or RK3588S
rem                                             board: GPU, video decoders, NPU,
rem                                             USB 2.0 ports.
rem                                             It checks the Windows and the
rem                                             firmware first (rk3588.ps1)
rem   install.cmd W:\ rk3588                    the same into a Windows that is
rem                                             not running, and with them the
rem                                             drivers for its disks, buses
rem                                             and network
rem   install.cmd W:\ rk3588 /base              only those of them it needs to
rem                                             start: disks, buses, network,
rem                                             USB 2.0. The installer does it
rem                                             (tools\woa-deploy\rk3588)
rem   install.cmd /uninstall rk3588             removes what /online installed
rem                                             (uninstall-online.ps1)
rem   install.cmd W:\ rk3576                    any other RK3576 board whose
rem   install.cmd /online rk3576                firmware is built from
rem                                             edk2-rk3576: the drivers of the
rem                                             SoC (drivers.tsv says which).
rem                                             /online checks the Windows and
rem                                             the firmware first
rem   install.cmd /online rk3588 /gputable      the same for a firmware that
rem   install.cmd /online rk3576 /gputable      does not describe the GPU: also
rem                                             puts an ACPI table with it into
rem                                             System32\acpitabl.dat, after
rem                                             more checks (gputable.ps1).
rem                                             /nogpu and /novideo after it
rem                                             leave a part out, /yes answers
rem                                             its question
rem   install.cmd /uninstall rk3576             takes that table out again
rem                                             (/uninstall rk3588 does too)
rem   install.cmd /online rk3588 /window        for a program that has asked its
rem                                             user in a window, with or
rem                                             without /gputable: asks nothing,
rem                                             turns test signing on and
rem                                             hibernation off when needed, and
rem                                             ends with one line for the
rem                                             program (README.md, "From
rem                                             another program"). /uninstall
rem                                             knows it too
rem   install.cmd /online rk3588 /keep          a newer package with what is
rem                                             there: the table stays, with its
rem                                             parts, when there is one of ours,
rem                                             and never comes by itself
rem
rem Which drivers go in depends on the target's Windows build:
rem boards\<board>-builds.txt (and -builds-optional.txt) give each driver the
rem builds it is for (drivers.tsv's os column), and the ones that cover the
rem build are installed: a Windows 10 build of a driver (dwc_eqos10) on
rem Windows 10, its Windows 11 build (dwc_eqos) from 22000. boards\skipped.txt
rem names what has no build for the target yet, and this says so.
rem
rem Wi-Fi (bcmwlwdi on Windows 10, bcmwlwifi on Windows 11, in the
rem selection; TaishanPi 3M, CM5-IO and TaishanPi 1M)
rem needs Broadcom firmware this package cannot carry: install-firmware.ps1
rem downloads it (pinned, SHA-256 checked) into the target's
rem System32\drivers\brcm, -Chip 43456, 43752 or 43430. /online runs it from
rem install-online.ps1; offline it runs here when PowerShell and a network
rem are there (not in a plain WinPE), and otherwise says to run it after the
rem first boot. Either way the drivers are installed. The same run fetches
rem the module's Bluetooth patchram for bcm4345bt, so it also runs when only
rem bcm4345bt is in the selection (Windows 11).
rem
rem /optional: rkvenc, the experimental video encoder, where it is not in the
rem selection already (TaishanPi 3M). drivers\rkvenc\encoder.ps1 -Off turns it
rem off, encoder.ps1 -Remove removes it.
rem
rem TaishanPi 4M (RK3588): maliwddm needs the G610's firmware
rem (install-gpu-firmware.ps1: mali_csffw.bin into System32\drivers) and
rem rtw8852bewifi the RTL8852B files (drivers\rtw8852bewifi\install-firmware.ps1:
rem System32\drivers\rtw89), rtkbtusb the Bluetooth patch
rem (drivers\rtkbtusb\install-firmware.ps1: System32\drivers\rtl_bt),
rem downloaded the same way.
rem
rem /online first checks that this computer has the chip of <board>, and
rem changes nothing when it has not (chip.ps1).
rem
rem <board> is tspi3m, cm5io, rock4d, tspi1m (TaishanPi 1M, RK3566) or
rem tspi4m (TaishanPi 4M, RK3588); rk3576 is any other RK3576 board with
rem firmware from edk2-rk3576, rk3588 any other RK3588 board.
rem boards\<board>.txt lists the driver
rem folders installed by default, boards\<board>-optional.txt the ones added
rem with /optional (untested on that board). manifest.json says what each is.
rem
rem Offline, DISM only adds the packages to the image's DriverStore. An
rem image that already has the SD/eMMC hosts (dwcsdhc, dwcmshc) installed
rem keeps their service ImagePath unless DISM moves it; that has not been
rem checked on a board (install-online.ps1 step 3b says why it matters:
rem dwcmshc is one service for the SD slot and the SDIO host). After the
rem first boot, install.cmd /online <board> points those services at the
rem newest staged image when they are not on it, and does nothing when they
rem are.
rem
rem The packages are test-signed: the Windows needs test signing on
rem (bcdedit /set testsigning on). Their certificates are trusted, offline by
rem certs\trust-offline.cmd: an untrusted driver ranks behind any inbox one,
rem whatever its ID, and a Windows update that registers stornvme again would
rem get the NVMe drive back.
rem
rem Copyright (c) 2026 Ga Hing Woo ^<gahing@gahingwoo.com^>
rem SPDX-License-Identifier: GPL-2.0-only
setlocal enableextensions enabledelayedexpansion
set HERE=%~dp0
set T=%~1
set B=%~2
if "%T%"=="" goto :usage
if "%B%"=="" goto :usage
if not exist "%HERE%boards\%B%.txt" (
  echo There is no board %B% in this package ^(boards\%B%.txt^).
  exit /b 2
)
set OPTARG=%~3
set VER=unknown
if exist "%HERE%VERSION.txt" set /p VER=<"%HERE%VERSION.txt"
echo Rockchip driver package %VER%, board %B%.

if /i "%T%"=="/online" goto :online
if /i "%T%"=="/uninstall" goto :uninstall
set BASE=
if /i "%OPTARG%"=="/base" set BASE=1
if defined BASE if not exist "%HERE%boards\%B%-base-builds.txt" (
  echo /base is for board rk3588: install.cmd W:\ rk3588 /base.
  exit /b 2
)

if /i "%OPTARG%"=="/gputable" (
  echo /gputable goes into a running Windows only: install.cmd /online %B% /gputable.
  exit /b 2
)

if "%T:~-1%"=="\" set T=%T:~0,-1%
if not exist "%T%\Windows\System32\config\SYSTEM" (
  echo No Windows at %T%\ ^(no %T%\Windows\System32\config\SYSTEM^).
  exit /b 2
)
rem Which Windows: the build picks the drivers (:lists).
set BUILD=
reg load HKLM\RKDRVSW "%T%\Windows\System32\config\SOFTWARE" >nul 2>&1
if not errorlevel 1 (
  for /f "tokens=3" %%v in ('reg query "HKLM\RKDRVSW\Microsoft\Windows NT\CurrentVersion" /v CurrentBuildNumber 2^>nul ^| find "CurrentBuildNumber"') do set BUILD=%%v
  reg unload HKLM\RKDRVSW >nul 2>&1
)
if "%BUILD%"=="" (
  echo Could not read the Windows build of %T%\ ^(its SOFTWARE hive^); taking the Windows 11 ^(22000^) drivers.
  set BUILD=22000
)
call :lists %BUILD%
set E=0
for %%L in (%LISTS%) do (
  for /f "usebackq eol=# delims=" %%d in (%%L) do (
    echo Adding %%d.
    dism /English /Image:%T%\ /Add-Driver /Driver:"%HERE%drivers\%%d" /Recurse /ForceUnsigned >nul || (
      echo DISM could not add %%d ^(exit !errorlevel!^).
      set E=1
    )
  )
)
rem rk3xnvme (Windows 10) or rk3xnvme11 (TaishanPi 4M) in the selection:
rem win10-nvme.cmd keeps stornvme off the NVMe controller, where it faults
rem (bugcheck 0x7E) or hangs. bcmwlwdi, bcmwlwifi or bcm4345bt: the module's
rem firmware, Wi-Fi files and Bluetooth patchram.
rem RK3588: the G610 firmware, TaishanPi 4M: the RTL8852B one too (see the top).
rem Compared here, not with findstr: WinPE has no findstr.exe, so none of
rem these was ever set there.
set NV=
set WIFI=
set ENC=
set FWG610=
set FWRTW=
set FWRTKBT=
for %%L in (%LISTS%) do for /f "usebackq eol=# delims=" %%d in (%%L) do (
  for %%w in (rk3xnvme rk3xnvme11) do if /i "%%d"=="%%w" set NV=1
  for %%w in (bcmwlwdi bcmwlwifi bcm4345bt) do if /i "%%d"=="%%w" set WIFI=1
  if /i "%%d"=="rkvenc" set ENC=1
  for %%b in (tspi4m rk3588) do if /i "%B%"=="%%b" if /i "%%d"=="maliwddm" set FWG610=1
  if /i "%B%"=="tspi4m" (
    if /i "%%d"=="rtw8852bewifi" set FWRTW=1
    if /i "%%d"=="rtkbtusb" set FWRTKBT=1
  )
)
if exist "%SEL%" del "%SEL%" >nul 2>&1
if not "%E%"=="0" exit /b 1
if defined NV (
  call "%HERE%win10-nvme.cmd" %T%\ %B% || exit /b 1
)
if defined BASE (
  call :no_sata || exit /b 1
)
call :trust || exit /b 1
if defined WIFI call :wifi_firmware
if defined FWG610 call :script_firmware "install-gpu-firmware.ps1" "Mali-G610 firmware mali_csffw.bin"
if defined FWRTW call :script_firmware "drivers\rtw8852bewifi\install-firmware.ps1" "RTL8852B Wi-Fi firmware"
if defined FWRTKBT call :script_firmware "drivers\rtkbtusb\install-firmware.ps1" "RTL8852B Bluetooth patch"
if defined ENC echo rkvenc: after the first boot, as administrator: powershell -ExecutionPolicy Bypass -File drivers\rkvenc\encoder.ps1 -On ^(needs "Video encoder (experimental)" on in the firmware setup^).
echo Rockchip drivers %VER% added to %T%\.
if defined BASE exit /b 0
echo If %T%\ already had Rockchip drivers: after its first boot, run install.cmd /online %B% once, which moves the SD/eMMC host services to the new image if DISM did not and removes the audio devices an older package left behind.
echo If that Windows has started before: after its next boot, run install.cmd /online %B% once. A device that got no driver at the first start ^(code 28^) does not take one added from outside by itself.
exit /b 0

:no_sata
rem Windows stops at the start with a drive on the RK3588's SATA ports: its
rem storahci is not made for a controller that does not see the CPU caches.
rem Without it the drive is just not there. Start 0 in
rem HKLM\SYSTEM\CurrentControlSet\Services\storahci turns it on again.
reg load HKLM\RKDRVSY "%T%\Windows\System32\config\SYSTEM" >nul 2>&1 || (
  echo Could not load the SYSTEM hive of %T%\.
  exit /b 1
)
set SA=0
set K=HKLM\RKDRVSY\ControlSet001\Services\storahci
reg query "%K%" >nul 2>&1
if not errorlevel 1 (
  reg delete "%K%\StartOverride" /f >nul 2>&1
  reg add "%K%" /v Start /t REG_DWORD /d 4 /f >nul 2>&1 || set SA=1
)
reg unload HKLM\RKDRVSY >nul 2>&1
if not "%SA%"=="0" (
  echo Could not disable the storahci service.
  exit /b 1
)
echo Disabled the storahci service: a SATA drive hangs Windows on the RK3588.
exit /b 0

:trust
if not exist "%HERE%certs\trust-offline.cmd" exit /b 0
reg load HKLM\RKDRVTR "%T%\Windows\System32\config\SOFTWARE" >nul 2>&1 || (
  echo Could not load the SOFTWARE hive of %T%\.
  exit /b 1
)
call "%HERE%certs\trust-offline.cmd" HKLM\RKDRVTR
set TR=%errorlevel%
reg unload HKLM\RKDRVTR >nul 2>&1
if not "%TR%"=="0" (
  echo Could not trust the drivers' certificates in %T%\.
  exit /b 1
)
echo The drivers' certificates are trusted in %T%\.
exit /b 0

:wifi_firmware
set CHIP=
if /i "%B%"=="tspi3m" set CHIP=43456
if /i "%B%"=="cm5io" set CHIP=43752
if /i "%B%"=="tspi1m" set CHIP=43430
if "%CHIP%"=="" exit /b 0
set FWLATER=after the first boot, from an administrator prompt with a network: powershell -ExecutionPolicy Bypass -File install-firmware.ps1 -Chip %CHIP% ^(then restart^)
call :native_ps
if not defined PS (
  echo Wi-Fi firmware and Bluetooth patchram not installed: no PowerShell here. Run it !FWLATER!.
  exit /b 0
)
echo Wi-Fi firmware and Bluetooth patchram ^(BCM%CHIP%^) into %T%\Windows\System32\drivers\brcm.
"%PS%" -NoProfile -ExecutionPolicy Bypass -File "%HERE%install-firmware.ps1" -Chip %CHIP% -WindowsDir "%T%\Windows"
if errorlevel 1 echo Wi-Fi firmware and Bluetooth patchram not installed. Run it !FWLATER!.
exit /b 0

:script_firmware
rem %1 the script, relative to the package; %2 what it installs.
set FWLATER=after the first boot, from an administrator prompt with a network: powershell -ExecutionPolicy Bypass -File %~1 ^(then restart^)
call :native_ps
if not defined PS (
  echo %~2 not installed: no PowerShell here. Run it !FWLATER!.
  exit /b 0
)
echo %~2 into %T%\Windows\System32\drivers.
"%PS%" -NoProfile -ExecutionPolicy Bypass -File "%HERE%%~1" -WindowsDir "%T%\Windows"
if errorlevel 1 echo %~2 not installed. Run it !FWLATER!.
exit /b 0

:native_ps
rem PS = a native Windows PowerShell: from a 32-bit cmd (Windows 10 on Arm
rem may start an x86 one) System32 is redirected, Sysnative is the real one.
set PS=
if exist "%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe" (
  set "PS=%SystemRoot%\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
) else if exist "%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" (
  set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
)
exit /b 0

:lists
rem %1 = the build. Sets LISTS to the drivers for that build (a list file
rem written from boards\<board>-builds*.txt) and names what has no build for it.
set SEL=
if not exist "%HERE%boards\%B%-builds.txt" goto :lists_old
set SEL=%TEMP%\rk3576-drivers-%B%-%RANDOM%.txt
type nul > "%SEL%"
set BL="%HERE%boards\%B%-builds.txt"
if exist "%HERE%boards\%B%-base-builds.txt" set BL="%HERE%boards\%B%-base-builds.txt" %BL%
if defined BASE set BL="%HERE%boards\%B%-base-builds.txt"
if /i "%OPTARG%"=="/optional" set BL=%BL% "%HERE%boards\%B%-builds-optional.txt"
for %%L in (%BL%) do (
  if exist %%L for /f "usebackq eol=# tokens=1-3 delims=	" %%a in (%%L) do (
    if %1 GEQ %%b if %1 LEQ %%c if not defined IN_%%a (
      set IN_%%a=1
      >>"%SEL%" echo %%a
    )
  )
)
set LISTS="%SEL%"
if %1 LSS 22000 (echo Windows build %1: the Windows 10 drivers.) else (echo Windows build %1: the Windows 11 drivers.)
if exist "%HERE%boards\skipped.txt" (
  for /f "usebackq eol=# tokens=1-4,* delims=	" %%a in ("%HERE%boards\skipped.txt") do (
    if %1 GEQ %%b if %1 LEQ %%c if not defined BASE (
      echo ,%%d, | find ",%B%," >nul && echo Skipped %%a ^(%%e^): it has no driver for build %1 yet.
    )
  )
)
exit /b 0

:lists_old
rem A package from before boards\<board>-builds.txt: the two lists.
set OSK=
if %1 LSS 22000 set OSK=-win10
if not exist "%HERE%boards\%B%%OSK%.txt" set OSK=
set LISTS="%HERE%boards\%B%%OSK%.txt"
if /i "%OPTARG%"=="/optional" set LISTS=%LISTS% "%HERE%boards\%B%%OSK%-optional.txt"
echo Windows build %1.
exit /b 0

:online
net session >nul 2>&1 || (
  echo Run this from an administrator command prompt.
  exit /b 2
)
set OPT=
set NO=
for %%o in ("%~3" "%~4" "%~5" "%~6" "%~7" "%~8" "%~9") do (
  if /i "%%~o"=="/optional" set OPT=!OPT! -Optional
  if /i "%%~o"=="/gputable" set OPT=!OPT! -GpuTable
  if /i "%%~o"=="/yes" set OPT=!OPT! -Yes
  if /i "%%~o"=="/window" set OPT=!OPT! -Window
  if /i "%%~o"=="/keep" set OPT=!OPT! -Keep
  for %%p in (gpu video) do if /i "%%~o"=="/no%%p" set NO=!NO!%%p,
)
if defined NO set OPT=!OPT! -Without "!NO!"
call :native_ps
if not defined PS set PS=powershell
"%PS%" -NoProfile -ExecutionPolicy Bypass -File "%HERE%install-online.ps1" -Board %B% %OPT%
exit /b %errorlevel%

:uninstall
set OPT=
if /i "%~3"=="/window" set OPT=-Window
if /i not "%B%"=="rk3588" if /i not "%B%"=="rk3576" (
  echo Only install.cmd /online rk3588 keeps a record to uninstall from, and /gputable.
  exit /b 2
)
net session >nul 2>&1 || (
  echo Run this from an administrator command prompt.
  exit /b 2
)
call :native_ps
if not defined PS set PS=powershell
"%PS%" -NoProfile -ExecutionPolicy Bypass -File "%HERE%uninstall-online.ps1" -Board %B% %OPT%
exit /b %errorlevel%

:usage
echo Usage: install.cmd W:\ ^<board^> [/optional]
echo        install.cmd W:\ rk3588 [/base]
echo        install.cmd /online ^<board^> [/optional]
echo        install.cmd /online rk3588
echo        install.cmd /online rk3588^|rk3576 /gputable [/nogpu] [/novideo] [/yes]
echo        install.cmd /online rk3588^|rk3576 /keep
echo        install.cmd /uninstall rk3588^|rk3576
echo ^<board^>: tspi3m, cm5io, rock4d, tspi1m or tspi4m;
echo          rk3576 for any other RK3576 board with firmware from edk2-rk3576;
echo          rk3588 for any other RK3588 board
exit /b 2
