@echo off
rem ---------------------------------------------------------------------------
rem soc-drivers.cmd - add this stick's woa-drivers to an offline Windows,
rem leaving out the packages that clash with worproject's on RK3588.
rem
rem   soc-drivers.cmd <Windows root, e.g. W:\> <drivers dir> <log>
rem   soc-drivers.cmd /plan <drivers dir>     (processor name in WOA_PLAN_CPU)
rem
rem edk2-rk3576 took its ACPI IDs from edk2-rk3588, so on an RK3588 board
rem (TaishanPi 4M, running worproject's Rockchip-Windows-Drivers) three of our
rem packages match a device they must not drive:
rem   dwcmshc  ACPI\RKCPFE2C  RK3576 SD slot. On RK3588 the SD slot too, but
rem                           ours refuses it (its clock register is the
rem                           RK3576 CRU's); worproject's dwcmshc drives it.
rem   rk3xspi  ACPI\RKCP3003  RK3576 SPI. On RK3588 the I2S controllers,
rem                           worproject's rk3xi2sbus.
rem   csaudiork3x CSAUDIO\RK&CLTR  the audio endpoints worproject's rk3xi2sbus
rem                           makes there: ours drives the RK3576 SAI, and
rem                           worproject's csaudiork3x the RK3588 I2S-TDM.
rem worproject's INFs match the same hardware ID and set no FeatureScore, so
rem PnP ranks both the same and takes the newer DriverVer, usually ours: the
rem SD slot, the I2S or its audio endpoints would end up on a driver that
rem refuses them. The INFs cannot leave RK3588 out, the ID is the same on
rem both SoCs. So on RK3588 these three are not added. Everything else is: the generic drivers serve
rem both SoCs and the rest match no ID the RK3588 firmware publishes.
rem
rem The SoC is the processor name the firmware puts in SMBIOS type 4
rem (HARDWARE\DESCRIPTION\System\CentralProcessor\0 ProcessorNameString:
rem "Rockchip RK3576", "Rockchip RK3588", "Rockchip RK3588S").
rem On any other SoC this is one DISM call over the whole folder, as before.
rem
rem Only the boot set goes into the offline Windows: the packages that
rem boot-set.tsv (beside this script) marks "offline" for this SoC. Every
rem other package is copied to <Windows root>woa-late\drivers\<dir> and is
rem installed after the first sign-in by late-drivers.ps1, one after the
rem other, the GPU last, so that a faulty driver can neither stop the first
rem start nor block the setup pages. SetupComplete.cmd of that Windows gets
rem a line that makes the task woa-late-drivers (SYSTEM, at sign-in).
rem
rem The old behaviour, every package offline: "soc-drivers.cmd /all ...",
rem WOA_ALL_DRIVERS=1, or a file all-drivers.txt beside this script. It is
rem also what happens on a SoC boot-set.tsv has no rows for, and when
rem boot-set.tsv is missing.
rem WOA_DEPLOY_MINDRIVERS=1 (autodeploy.cmd, the install after three starts
rem without a desktop) wins over these three: the boot set only.
rem
rem RK3588: once rk3xnvme11 is in, win10-nvme.cmd (beside this script on the
rem medium) takes the inbox stornvme off the NVMe controller of that Windows;
rem see :nvme88. deploy-windows.cmd and add-drivers.cmd both come through here.
rem
rem /plan takes the processor name from WOA_PLAN_CPU, prints "add <dir>",
rem "late <dir>" or "skip <dir>" for each driver folder, then "soc=<SoC>" and
rem "set=boot" or "set=all", and changes nothing. CI runs it
rem (tests/soc-drivers.ps1).
rem ---------------------------------------------------------------------------
setlocal enabledelayedexpansion
set SKIP3588=dwcmshc rk3xspi csaudiork3x
set "HERE=%~dp0"
set "TSV=%HERE%boot-set.tsv"
set ALL=
if defined WOA_ALL_DRIVERS set ALL=1
if exist "%HERE%all-drivers.txt" set ALL=1
if /i "%~1"=="/all" set ALL=1
if /i "%~1"=="/all" shift
rem autodeploy.cmd sets this for the install after three starts without a
rem desktop: the boot set, whatever the switches above say.
if defined WOA_DEPLOY_MINDRIVERS set ALL=
set PLAN=
set CPU=
if /i "%~1"=="/plan" set PLAN=1
if defined PLAN (
  set "DRV=%~2"
  set "CPU=!WOA_PLAN_CPU!"
) else (
  set "IMG=%~1"
  set "DRV=%~2"
  set "LOG=%~3"
)
if not defined PLAN for /f "tokens=2,*" %%a in ('reg query "HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\0" /v ProcessorNameString 2^>nul ^| find "ProcessorNameString"') do set "CPU=%%b"

set SOC=other
if defined CPU if not "!CPU:RK3588=!"=="!CPU!" set SOC=RK3588
rem FAM: the SoC as boot-set.tsv names it.
set FAM=
if defined CPU if not "!CPU:RK3576=!"=="!CPU!" set FAM=RK3576
if defined CPU if not "!CPU:RK3566=!"=="!CPU!" set FAM=RK3566
if "%SOC%"=="RK3588" set FAM=RK3588
if not defined FAM set ALL=1
if not exist "%TSV%" set ALL=1
set SET=boot
if defined ALL set SET=all

if defined PLAN goto :plan

echo cpu=!CPU! soc=%SOC% set=%SET% >> "%LOG%"
if defined ALL if not "%SOC%"=="RK3588" (
  dism /English /Image:%IMG% /Add-Driver /Driver:"%DRV%" /Recurse /ForceUnsigned >> "%LOG%" 2>&1 || exit /b 1
  exit /b 0
)
if "%SOC%"=="RK3588" echo RK3588: leaving out %SKIP3588%, worproject's drivers serve their IDs here.
set "LATE=%IMG%"
if not "!LATE:~-1!"=="\" set "LATE=!LATE!\"
set "WINROOT=!LATE!"
set "LATE=!LATE!woa-late"
set ANYLATE=
set NVME11=
for /d %%d in ("%DRV%\*") do (
  call :class "%%~nxd"
  if "!CLASS!"=="skip" echo skip %%~nxd >> "%LOG%"
  if "!CLASS!"=="add" (
    echo add %%~nxd >> "%LOG%"
    if /i "%%~nxd"=="rk3xnvme11" set NVME11=1
    dism /English /Image:%IMG% /Add-Driver /Driver:"%%~fd" /Recurse /ForceUnsigned >> "%LOG%" 2>&1 || exit /b 1
  )
  if "!CLASS!"=="late" (
    echo late %%~nxd >> "%LOG%"
    if not defined ANYLATE (
      if exist "!LATE!\drivers" rmdir /s /q "!LATE!\drivers" >> "%LOG%" 2>&1
      mkdir "!LATE!\drivers" >> "%LOG%" 2>&1
      type nul > "!LATE!\order.txt"
    )
    set ANYLATE=1
    xcopy /e /i /q /y /h "%%~fd" "!LATE!\drivers\%%~nxd\" >> "%LOG%" 2>&1 || exit /b 1
    >> "!LATE!\order.txt" echo %%~nxd
  )
)
if defined NVME11 call :nvme88 || exit /b 1
if not defined ANYLATE exit /b 0
echo The other drivers are installed after the first sign-in ^(C:\woa-late^).
copy /y "%HERE%late-drivers.ps1" "!LATE!\" >> "%LOG%" 2>&1 || exit /b 1
rem The task that runs it. SetupComplete.cmd runs as SYSTEM at the end of
rem Windows' own setup, before the first setup page.
set "SC=!WINROOT!Windows\Setup\Scripts"
if not exist "!SC!" mkdir "!SC!" >> "%LOG%" 2>&1
findstr /c:"woa-late-drivers" "!SC!\SetupComplete.cmd" >nul 2>&1 && exit /b 0
>> "!SC!\SetupComplete.cmd" echo schtasks /create /f /tn woa-late-drivers /sc onlogon /ru SYSTEM /rl highest /tr "powershell.exe -NoProfile -ExecutionPolicy Bypass -File C:\woa-late\late-drivers.ps1"
exit /b 0

:plan
for /d %%d in ("%DRV%\*") do (
  call :class "%%~nxd"
  echo !CLASS! %%~nxd
)
echo soc=%SOC%
echo set=%SET%
exit /b 0

:nvme88
rem RK3588 with rk3xnvme11 added: the inbox stornvme hangs Windows there and,
rem being inbox, outranks a test-signed driver. win10-nvme.cmd (from
rem tools\rk3576-drivers, beside this script on the medium) takes
rem stornvme.inf out of PCI\CC_010802 in this Windows and disables its
rem service. Without it a board with an NVMe drive may hang at its first
rem start, so a medium that lacks the script stops here.
if not exist "%HERE%win10-nvme.cmd" (
  echo win10-nvme.cmd is not on this medium ^(%HERE%^). Stopping: without it
  echo Windows may hang on the NVMe controller of the RK3588. Make the medium again.
  echo win10-nvme.cmd missing beside soc-drivers.cmd >> "%LOG%"
  exit /b 1
)
echo RK3588: taking the inbox NVMe driver off the NVMe controller.
call "%HERE%win10-nvme.cmd" "!WINROOT!" tspi4m >> "%LOG%" 2>&1
if errorlevel 1 (
  echo win10-nvme.cmd failed: the inbox NVMe driver is still in place. Stopping.
  exit /b 1
)
exit /b 0

:class
rem In: a driver folder's name. Out: CLASS = skip, add or late.
set CLASS=late
if "%SOC%"=="RK3588" for %%s in (%SKIP3588%) do if /i "%~1"=="%%s" set CLASS=skip
if "!CLASS!"=="skip" exit /b 0
if defined ALL (
  set CLASS=add
  exit /b 0
)
for /f "usebackq eol=# tokens=1-5" %%a in ("%TSV%") do if /i "%%c"=="%~1" (
  set "W=%%e"
  set HIT=
  if /i "%%a"=="all" set HIT=1
  if /i "%%a"=="%FAM%" set HIT=1
  if defined HIT if not "!W:offline=!"=="!W!" set CLASS=add
)
exit /b 0
